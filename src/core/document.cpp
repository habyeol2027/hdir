#include "core/document.h"

#include <windows.h>
#include <objidl.h>
#include <ole2.h>
#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "core/i18n.h"
#include "core/path_util.h"
#include "core/zip.h"

namespace core {
namespace {

constexpr size_t kMaxPart = 256u << 20, kMaxText = 128u << 20;

void Put(std::string& out, const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    size_t at = out.size();
    out.resize(at + n);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data() + at, n, nullptr, nullptr);
}

// Lays out paragraphs and tables as lines of text, for both formats.
class Writer {
public:
    std::string out;

    void Paragraph() {
        if (cells_.empty()) { if (started_) out += '\n'; }
        else if (cells_.back().text) space_ = true;
        started_ = true;
    }
    void Text(std::wstring s) {
        if (s.empty()) return;
        if (space_) out += ' ';
        space_ = false;
        if (!cells_.empty()) {  // a cell stays on its line
            for (auto& c : s) if (c == L'\n') c = L' ';
            cells_.back().text = true;
        }
        Put(out, s);
    }
    void TableBegin() {
        space_ = false;
        if (cells_.empty() && !out.empty() && out.back() != '\n') out += '\n';
        cells_.push_back({});
    }
    void Cell(int row) {
        if (cells_.empty()) return;
        auto& c = cells_.back();
        space_ = false;
        if (c.any) out += row == c.row ? " | " : cells_.size() > 1 ? " / " : "\n";
        c.any = true;
        c.row = row;
        c.text = false;
    }
    void TableEnd() {
        if (cells_.empty()) return;
        cells_.pop_back();
        space_ = false;
        if (!cells_.empty()) cells_.back().text = true;
    }

private:
    struct Table { int row = 0; bool any = false, text = false; };
    std::vector<Table> cells_;
    bool started_ = false, space_ = false;
};

// ---- HWP 5: an OLE compound file with compressed streams of records ----

template <class T>
struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
};

bool ReadStream(IStorage* s, const std::wstring& name, std::string& out) {
    Com<IStream> st;
    if (FAILED(s->OpenStream(name.c_str(), nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &st.p))) return false;
    std::vector<char> b(65536);
    ULONG n;
    while (out.size() < kMaxPart && SUCCEEDED(st->Read(b.data(), (ULONG)b.size(), &n)) && n) out.append(b.data(), n);
    return true;
}

bool Inflate(const std::string& in, std::string& out) {
    z_stream s{};
    if (inflateInit2(&s, -MAX_WBITS) != Z_OK) return false;
    s.next_in = (Bytef*)in.data();
    s.avail_in = (uInt)in.size();
    std::vector<char> b(65536);
    int r;
    do {
        s.next_out = (Bytef*)b.data();
        s.avail_out = (uInt)b.size();
        r = inflate(&s, Z_NO_FLUSH);
        out.append(b.data(), b.size() - s.avail_out);
    } while (r == Z_OK && out.size() < kMaxPart);
    inflateEnd(&s);
    return r == Z_STREAM_END || !out.empty();  // a cut-off file still shows what it has
}

unsigned U2(const char* p) { return (unsigned char)p[0] | (unsigned char)p[1] << 8; }
unsigned U4(const char* p) { return U2(p) | U2(p + 2) << 16; }

std::wstring ParaText(const char* p, size_t bytes) {
    std::wstring s;
    for (size_t i = 0, n = bytes / 2; i < n;) {
        unsigned c = U2(p + i * 2);
        if (c >= 32) { s += (wchar_t)c; ++i; continue; }
        // Control characters take 1 or 8 places.
        if (c == 9) s += L'\t';
        else if (c == 10) s += L'\n';
        else if (c == 24) s += L'-';
        else if (c == 30 || c == 31) s += L' ';
        i += c == 0 || c == 10 || c == 13 || c >= 24 ? 1 : 8;
    }
    return s;
}

void Section(const std::string& d, Writer& w) {
    enum { PARA_HEADER = 66, PARA_TEXT = 67, CTRL_HEADER = 71, LIST_HEADER = 72 };
    std::vector<unsigned> tables;  // levels of the open tables
    for (size_t at = 0; at + 4 <= d.size() && w.out.size() < kMaxText;) {
        unsigned h = U4(d.data() + at), tag = h & 0x3FF, level = h >> 10 & 0x3FF;
        size_t size = h >> 20;
        at += 4;
        if (size == 0xFFF) {
            if (at + 4 > d.size()) break;
            size = U4(d.data() + at);
            at += 4;
        }
        if (size > d.size() - at) break;
        const char* p = d.data() + at;
        at += size;
        while (!tables.empty() && level <= tables.back()) { w.TableEnd(); tables.pop_back(); }
        if (tag == PARA_HEADER) w.Paragraph();
        else if (tag == PARA_TEXT) w.Text(ParaText(p, size));
        else if (tag == CTRL_HEADER && size >= 4 && U4(p) == 0x74626C20 /* "tbl " */) { w.TableBegin(); tables.push_back(level); }
        else if (tag == LIST_HEADER && !tables.empty() && level == tables.back() + 1 && size >= 12) w.Cell((int)U2(p + 10));
    }
    for (; !tables.empty(); tables.pop_back()) w.TableEnd();
}

bool Blank(const std::string& s) { return s.find_first_not_of(" \r\n\t|/") == std::string::npos; }

DocumentText ReadHwp5(const std::wstring& path) {
    DocumentText r;
    Com<IStorage> root, body;
    std::string head;
    if (FAILED(StgOpenStorageEx(ToApiPath(path).c_str(), STGM_READ | STGM_TRANSACTED | STGM_SHARE_DENY_NONE, STGFMT_STORAGE, 0, nullptr, nullptr,
                                __uuidof(IStorage), (void**)&root.p)) ||
        !ReadStream(root.p, L"FileHeader", head) || head.size() < 40 || head.compare(0, 17, "HWP Document File")) {
        r.error = Tr(L"The file is damaged or not a Hangul document (HWP 5.0 or later).");
        return r;
    }
    unsigned flags = U4(head.data() + 36);
    if (flags & 2) { r.error = Tr(L"Documents with a password cannot be shown."); return r; }
    if (flags & 4) {  // a protected "distribution" document: only its preview is readable
        std::string p;
        if (ReadStream(root.p, L"PrvText", p)) {
            std::wstring w(p.size() / 2, 0);
            memcpy(w.data(), p.data(), w.size() * 2);
            Put(r.text, w);
        }
        r.note = Tr(L"A protected document: only the preview of its beginning is shown");
    } else if (SUCCEEDED(root->OpenStorage(L"BodyText", nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, nullptr, 0, &body.p))) {
        Writer w;
        for (int i = 0; w.out.size() < kMaxText; ++i) {
            std::string raw, data;
            if (!ReadStream(body.p, L"Section" + std::to_wstring(i), raw)) break;
            if (!(flags & 1)) data.swap(raw);
            else if (!Inflate(raw, data)) continue;
            Section(data, w);
        }
        r.text = std::move(w.out);
    }
    if (Blank(r.text)) r.error = Tr(L"There is no text in the document.");
    return r;
}

// ---- HWPX: XML files in a ZIP archive ----

std::wstring Entities(const std::string& s) {
    std::string t;
    for (size_t i = 0; i < s.size(); ++i) {
        size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (end == std::string::npos || end - i > 10) { t += s[i]; continue; }
        std::string n = s.substr(i + 1, end - i - 1);
        unsigned c = n == "lt" ? '<' : n == "gt" ? '>' : n == "amp" ? '&' : n == "quot" ? '"' : n == "apos" ? '\'' : 0;
        if (!c && n.size() > 1 && n[0] == '#') c = n[1] == 'x' ? strtoul(n.c_str() + 2, nullptr, 16) : strtoul(n.c_str() + 1, nullptr, 10);
        if (!c || c > 0x10FFFF) { t += s[i]; continue; }
        if (c < 0x10000) Put(t, std::wstring(1, (wchar_t)c));
        else Put(t, {(wchar_t)(0xD800 + ((c - 0x10000) >> 10)), (wchar_t)(0xDC00 + ((c - 0x10000) & 0x3FF))});
        i = end;
    }
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, t.data(), (int)t.size(), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, t.data(), (int)t.size(), w.data(), (int)w.size());
    return w;
}

void SectionXml(const std::string& x, Writer& w) {
    int text = 0;
    std::vector<int> rows;
    for (size_t at = 0; at < x.size() && w.out.size() < kMaxText;) {
        size_t lt = std::min(x.find('<', at), x.size());
        if (text > 0 && lt > at) w.Text(Entities(x.substr(at, lt - at)));
        if (lt + 1 >= x.size()) break;
        if (x.compare(lt, 4, "<!--") == 0) {
            size_t e = x.find("-->", lt);
            if (e == std::string::npos) break;
            at = e + 3;
            continue;
        }
        size_t gt = lt;  // a ">" may stand inside a quoted value
        for (char q = 0; gt < x.size() && (q || x[gt] != '>'); ++gt) {
            if (q) { if (x[gt] == q) q = 0; }
            else if (x[gt] == '"' || x[gt] == '\'') q = x[gt];
        }
        if (gt >= x.size()) break;
        bool close = x[lt + 1] == '/', empty = x[gt - 1] == '/';
        size_t b = lt + 1 + close, e = std::min(x.find_first_of(" \t\r\n/>", b), gt);
        std::string n = e > b ? x.substr(b, e - b) : "";
        n.erase(0, n.find(':') + 1);  // without the namespace
        at = gt + 1;
        if (n == "t") text += empty ? 0 : close ? -1 : 1;
        else if (n == "p" && !close) w.Paragraph();
        else if (text > 0 && n == "tab" && !close) w.Text(L"\t");
        else if (text > 0 && n == "lineBreak" && !close) w.Text(L"\n");
        else if (n == "tbl" && close) { w.TableEnd(); if (!rows.empty()) rows.pop_back(); }
        else if (n == "tbl" && !empty) { w.TableBegin(); rows.push_back(0); }
        else if (n == "tr" && !close && !rows.empty()) ++rows.back();
        else if (n == "tc" && !close && !rows.empty()) w.Cell(rows.back());
    }
}

DocumentText ReadHwpx(const std::wstring& path) {
    DocumentText r;
    std::string s;
    if (!ReadZipFile(path, L"META-INF\\manifest.xml", kMaxPart, s) && s.find("encryption-data") != std::string::npos) {
        r.error = Tr(L"Documents with a password cannot be shown.");
        return r;
    }
    Writer w;
    int n = 0;
    for (; w.out.size() < kMaxText; ++n) {
        s.clear();
        if (ReadZipFile(path, L"Contents\\section" + std::to_wstring(n) + L".xml", kMaxPart, s)) break;
        SectionXml(s, w);
    }
    r.text = std::move(w.out);
    if (!n) r.error = Tr(L"The file is damaged or not an HWPX document.");
    else if (Blank(r.text)) r.error = Tr(L"There is no text in the document.");
    return r;
}

bool Ends(const std::wstring& s, const wchar_t* e) {
    size_t n = wcslen(e);
    return s.size() > n && !_wcsicmp(s.c_str() + s.size() - n, e);
}

}  // namespace

bool IsHwpName(const std::wstring& p) { return Ends(p, L".hwp") || Ends(p, L".hwpx"); }

DocumentText ReadHwp(const std::wstring& path) {
    char sig[4] = {};  // some files carry the wrong one of the two extensions
    HANDLE h = CreateFileW(ToApiPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {"", Tr(L"The file cannot be opened."), L""};
    DWORD n;
    ReadFile(h, sig, 4, &n, nullptr);
    CloseHandle(h);
    return !memcmp(sig, "PK\3\4", 4) ? ReadHwpx(path) : ReadHwp5(path);
}

}  // namespace core
