#include "core/search.h"

#include "core/document.h"
#include "core/file_ops.h"
#include "core/filter.h"
#include "core/path_util.h"
#include "core/text_file.h"

namespace core {

static bool HasText(TextFile& f, const std::wstring& text, const std::atomic<bool>& cancel) {
    if (f.Find(f.Encode(text), 0, cancel) != TextFile::npos) return true;
    if (!f.binary()) return false;
    // Programs and documents hold text in either form.
    for (Encoding e : {Encoding::Utf8, Encoding::Utf16LE}) {
        std::string q;
        TextFile t;
        t.enc = e;
        q = t.Encode(text);
        f.enc = Encoding::Utf8;  // match at any byte, not only at even ones
        if (f.Find(q, 0, cancel) != TextFile::npos) return true;
    }
    return false;
}

SearchStats Search(const SearchOptions& o, const std::atomic<bool>& cancel, const std::function<void(SearchHit&&)>& found,
                   const std::function<void(const std::wstring&)>& visiting) {
    SearchStats st;
    NameFilter filter(o.name);
    ULONGLONG since = 0;
    if (o.days > 0) {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        since = (((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime) - (ULONGLONG)o.days * 864000000000ull;
    }
    bool filesOnly = !o.text.empty() || o.minSize > 0 || o.maxSize != ~0ull;

    std::vector<std::wstring> todo{o.folder};  // a list, not recursion: depth is not limited by the stack
    while (!todo.empty() && !cancel) {
        std::wstring dir = std::move(todo.back());
        todo.pop_back();
        if (visiting) visiting(dir);
        ListResult r = ListDirectory(dir, {o.hidden, false}, &cancel);
        if (r.error) {
            if (r.error != ERROR_CANCELLED) ++st.unreadable;
            continue;
        }
        SortEntries(r.entries, {});
        for (size_t i = r.entries.size(); o.subfolders && i-- > 0;) {
            auto& e = r.entries[i];
            if (!e.isDir()) continue;
            std::wstring p = JoinPath(dir, e.name);
            if ((e.attr & FILE_ATTRIBUTE_REPARSE_POINT) && Stat(p).link) continue;
            todo.push_back(p);
        }
        for (auto& e : r.entries) {
            if (cancel) break;
            ++st.scanned;
            if (e.isDir() ? filesOnly : e.size < o.minSize || e.size > o.maxSize) continue;
            if (since && (((ULONGLONG)e.mtime.dwHighDateTime << 32) | e.mtime.dwLowDateTime) < since) continue;
            if (!filter.Match(e.name)) continue;
            if (!o.text.empty()) {
                if (e.attr & (FILE_ATTRIBUTE_OFFLINE | 0x00400000 /* RECALL_ON_DATA_ACCESS */)) { ++st.onlineOnly; continue; }
                TextFile f;
                if (f.Open(JoinPath(dir, e.name))) { ++st.unreadable; continue; }
                if (IsHwpName(e.name)) {
                    DocumentText d = ReadHwp(JoinPath(dir, e.name));
                    if (d.error.empty()) f.OpenMemory(std::make_shared<const std::string>(std::move(d.text)));
                }
                if (!HasText(f, o.text, cancel)) continue;
            }
            found({dir, std::move(e)});
        }
    }
    return st;
}

}  // namespace core
