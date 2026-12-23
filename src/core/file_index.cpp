#include "core/file_index.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <string_view>
#include <thread>
#include <unordered_map>

#include "core/path_util.h"
#include "zlib.h"

namespace core {
namespace {

// UTF-8, but a half of a surrogate pair, which Windows allows in a name, is kept as it is.
void Encode(const wchar_t* s, std::vector<char>& out) {
    for (; *s; ++s) {
        uint32_t c = *s;
        if (c < 0x80) { out.push_back((char)c); continue; }
        if (c >= 0xD800 && c < 0xDC00 && s[1] >= 0xDC00 && s[1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (*++s - 0xDC00);
            out.push_back((char)(0xF0 | c >> 18));
            out.push_back((char)(0x80 | (c >> 12 & 63)));
        } else if (c < 0x800) {
            out.push_back((char)(0xC0 | c >> 6));
            out.push_back((char)(0x80 | (c & 63)));
            continue;
        } else {
            out.push_back((char)(0xE0 | c >> 12));
        }
        out.push_back((char)(0x80 | (c >> 6 & 63)));
        out.push_back((char)(0x80 | (c & 63)));
    }
}
// The text ends with a zero, so a damaged one is not read beyond its end. true: only ASCII.
bool Decode(const char* p, std::wstring& out) {
    out.clear();
    bool ascii = true;
    auto next = [&](uint32_t c) { return *p ? c << 6 | (*p++ & 63) : c << 6; };
    while (uint32_t c = (unsigned char)*p) {
        ++p;
        if (c < 0x80) { out += (wchar_t)c; continue; }
        ascii = false;
        if (c < 0xE0) out += (wchar_t)next(c & 31);
        else if (c < 0xF0) { c = next(c & 15); out += (wchar_t)next(c); }
        else {
            c = next(c & 7);
            c = next(c);
            c = next(c) - 0x10000;
            out += (wchar_t)(0xD800 + (c >> 10 & 0x3FF));
            out += (wchar_t)(0xDC00 + (c & 0x3FF));
        }
    }
    return ascii;
}
void DecodeLower(const char* p, std::wstring& out) {
    if (!Decode(p, out)) { CharLowerBuffW(out.data(), (DWORD)out.size()); return; }
    for (wchar_t& c : out) if (c >= L'A' && c <= L'Z') c += 32;
}

constexpr unsigned long long k1980 = 119600064000000000ull, kSecond = 10000000;  // FILETIME of 1980-01-01
uint32_t Seconds(const FILETIME& f) {
    unsigned long long t = (unsigned long long)f.dwHighDateTime << 32 | f.dwLowDateTime;
    return t <= k1980 ? 0 : (uint32_t)std::min((t - k1980) / kSecond, 0xFFFFFFFFull);
}
FILETIME Time(uint32_t s) {
    if (!s) return {};
    unsigned long long t = k1980 + s * kSecond;
    return {(DWORD)t, (DWORD)(t >> 32)};
}

uint32_t Hash(uint32_t parent, const std::wstring& lower) {
    uint32_t h = 2166136261u ^ parent * 2654435761u;
    for (wchar_t c : lower) h = (h ^ c) * 16777619u;
    return h ^ h >> 15;
}

// In alphabetical order.
constexpr std::wstring_view kDocuments[] = {L".csv", L".doc", L".docm", L".docx", L".epub", L".hwp", L".hwpx", L".key", L".md", L".mobi", L".numbers",
    L".odp", L".ods", L".odt", L".pages", L".pdf", L".ppt", L".pptm", L".pptx", L".rtf", L".txt", L".xls", L".xlsb", L".xlsm", L".xlsx", L".xps"};
constexpr std::wstring_view kPictures[] = {L".arw", L".avif", L".bmp", L".cr2", L".cr3", L".dng", L".gif", L".heic", L".heif", L".ico", L".jfif", L".jpeg",
    L".jpg", L".jxl", L".nef", L".orf", L".png", L".psd", L".raf", L".rw2", L".svg", L".tif", L".tiff", L".webp"};
constexpr std::wstring_view kVideos[] = {L".3gp", L".asf", L".avi", L".flv", L".m2ts", L".m4v", L".mkv", L".mov", L".mp4", L".mpeg", L".mpg", L".mts",
    L".ogv", L".ts", L".vob", L".webm", L".wmv"};
static_assert(std::is_sorted(std::begin(kDocuments), std::end(kDocuments)) && std::is_sorted(std::begin(kPictures), std::end(kPictures)) &&
              std::is_sorted(std::begin(kVideos), std::end(kVideos)));

bool OfKind(const std::wstring& lower, FileKind k) {
    size_t dot = lower.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0) return false;
    std::wstring_view x = std::wstring_view(lower).substr(dot);
    auto in = [&](auto& v) { return std::binary_search(std::begin(v), std::end(v), x); };
    return k == FileKind::Documents ? in(kDocuments) : k == FileKind::Pictures ? in(kPictures) : in(kVideos);
}

}  // namespace

struct FileIndex::Listing {
    struct Row { uint32_t name, time, created; unsigned long long size; uint8_t flags; };
    std::vector<Row> rows;
    std::vector<char> names;
    void Clear() { rows.clear(); names.clear(); }
    const char* Name(size_t i) const { return names.data() + rows[i].name; }
};

FileIndex::FileIndex(std::wstring root) : root_(std::move(root)) {
    name_ = {0};
    parent_ = {0};
    time_ = {0};
    created_ = {0};
    sizeLow_ = {0};
    sizeHigh_ = {0};
    flags_ = {kDir};
    names_ = {0};
}

DWORD FileIndex::List(const std::wstring& dir, bool top, Listing& out, const std::atomic<bool>& cancel) {
    out.Clear();
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileExW(ToApiPath(JoinPath(dir, L"*")).c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND ? 0 : e;  // an empty drive
    }
    DWORD error = 0;
    do {
        if (cancel) { error = ERROR_CANCELLED; break; }
        if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
        DWORD a = f.dwFileAttributes;
        bool link = (a & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(f.dwReserved0);
        if (top && (a & FILE_ATTRIBUTE_DIRECTORY) && !_wcsicmp(f.cFileName, L"$Recycle.Bin")) link = true;  // not looked into
        uint8_t flags = (uint8_t)((a & FILE_ATTRIBUTE_DIRECTORY ? kDir : 0) | (a & FILE_ATTRIBUTE_HIDDEN ? kHidden : 0) | (a & FILE_ATTRIBUTE_SYSTEM ? kSystem : 0) |
                                  (a & FILE_ATTRIBUTE_READONLY ? kReadOnly : 0) | (link ? kLink : 0));
        out.rows.push_back({(uint32_t)out.names.size(), Seconds(f.ftLastWriteTime), Seconds(f.ftCreationTime), (unsigned long long)f.nFileSizeHigh << 32 | f.nFileSizeLow, flags});
        Encode(f.cFileName, out.names);
        out.names.push_back(0);
    } while (FindNextFileW(h, &f));
    if (!error) {
        error = GetLastError();
        if (error == ERROR_NO_MORE_FILES) error = 0;
    }
    FindClose(h);
    return error;
}

// Grows by an eighth: twice as much, as a vector does by itself, would waste a lot here.
void FileIndex::Room(size_t items, size_t bytes) {
    auto grow = [](auto& v, size_t more) {
        if (v.capacity() < v.size() + more) v.reserve(v.size() + std::max(more, v.size() / 8 + 4096));
    };
    grow(name_, items);
    grow(parent_, items);
    grow(time_, items);
    grow(created_, items);
    grow(sizeLow_, items);
    grow(sizeHigh_, items);
    grow(flags_, items);
    grow(names_, bytes);
}

uint32_t FileIndex::Append(uint32_t folder, const Listing& l, size_t row) {
    const auto& r = l.rows[row];
    const char* s = l.Name(row);
    uint32_t id = (uint32_t)name_.size();
    name_.push_back((uint32_t)names_.size());
    names_.insert(names_.end(), s, s + strlen(s) + 1);
    parent_.push_back(folder);
    time_.push_back(r.time);
    created_.push_back(r.created);
    sizeLow_.push_back((uint32_t)r.size);
    sizeHigh_.push_back((uint16_t)std::min(r.size >> 32, 0xFFFFull));
    flags_.push_back(r.flags);
    ++alive_;
    if ((r.flags & kDir) && !slots_.empty()) Enter(id);
    return id;
}

// ---- Reading ----

bool FileIndex::Scan(std::vector<std::pair<uint32_t, std::wstring>> todo, IndexProgress* p, const std::atomic<bool>& cancel, int threads,
                     std::vector<uint32_t>* added) {
    std::mutex m;
    std::condition_variable more;
    int working = 0;
    bool rootFailed = false;
    auto work = [&] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Listing l;
        std::vector<std::pair<uint32_t, std::wstring>> kids;
        std::wstring name;
        std::unique_lock<std::mutex> lock(m);
        for (;;) {
            more.wait(lock, [&] { return !todo.empty() || !working || cancel; });
            if (cancel || todo.empty()) break;
            auto [folder, path] = std::move(todo.back());  // depth first keeps the list short
            todo.pop_back();
            ++working;
            lock.unlock();

            if (p) { std::lock_guard<std::mutex> g(p->m); p->dir = path; }
            DWORD error = List(path, folder == 0, l, cancel);
            kids.clear();
            std::vector<uint32_t> fresh;
            if (!l.rows.empty() && error != ERROR_CANCELLED) {
                std::unique_lock<std::shared_mutex> w(m_);
                if (names_.size() + l.names.size() < 0xFFFFFFFFull && name_.size() + l.rows.size() < 0xFFFFFFFEull) {
                    Room(l.rows.size(), l.names.size());
                    for (size_t i = 0; i < l.rows.size(); ++i) {
                        uint32_t id = Append(folder, l, i);
                        if (added) fresh.push_back(id);
                        if ((l.rows[i].flags & (kDir | kLink)) != kDir) continue;
                        Decode(l.Name(i), name);
                        kids.push_back({id, JoinPath(path, name)});
                    }
                }
            }
            if (p) p->items += l.rows.size();

            lock.lock();
            if (error && folder == 0) rootFailed = true;
            if (added) added->insert(added->end(), fresh.begin(), fresh.end());
            for (size_t i = kids.size(); i-- > 0;) todo.push_back(std::move(kids[i]));
            --working;
            more.notify_all();
        }
        more.notify_all();
    };
    if (threads <= 1) {
        int before = GetThreadPriority(GetCurrentThread());
        work();
        SetThreadPriority(GetCurrentThread(), before);
    } else {
        std::vector<std::thread> pool;
        for (int i = 0; i < threads; ++i) pool.emplace_back(work);
        for (auto& t : pool) t.join();
    }
    return !cancel && !rootFailed;
}

bool FileIndex::Build(IndexProgress& p, int threads) {
    bool ok = Scan({{0, root_}}, &p, p.cancel, threads, nullptr);
    std::unique_lock<std::shared_mutex> l(m_);
    name_.shrink_to_fit();
    parent_.shrink_to_fit();
    time_.shrink_to_fit();
    created_.shrink_to_fit();
    sizeLow_.shrink_to_fit();
    sizeHigh_.shrink_to_fit();
    flags_.shrink_to_fit();
    names_.shrink_to_fit();
    return ok;
}

// ---- Changes ----

void FileIndex::Enter(uint32_t id) {
    if (++folders_ * 2 > slots_.size()) return Rehash();
    std::wstring name;
    DecodeLower(names_.data() + name_[id], name);
    size_t mask = slots_.size() - 1, at = Hash(parent_[id], name) & mask;
    while (slots_[at]) at = (at + 1) & mask;
    slots_[at] = id;
}
void FileIndex::Rehash() {
    size_t n = 0;
    for (size_t i = 1; i < flags_.size(); ++i) n += (flags_[i] & (kDir | kDead)) == kDir;
    size_t size = 1024;
    while (size < n * 3) size *= 2;
    slots_.assign(size, 0);
    folders_ = 0;
    for (size_t i = 1; i < flags_.size(); ++i)
        if ((flags_[i] & (kDir | kDead)) == kDir) Enter((uint32_t)i);
}

uint32_t FileIndex::Resolve(const std::wstring& folder) const {
    size_t n = root_.size();
    if (folder.size() < n || _wcsnicmp(folder.c_str(), root_.c_str(), n)) return kNone;
    uint32_t at = 0;
    std::wstring part, name;
    for (size_t a = n; a < folder.size();) {
        if (folder[a] == L'\\') { ++a; continue; }
        size_t b = std::min(folder.find(L'\\', a), folder.size());
        part = folder.substr(a, b - a);
        CharLowerBuffW(part.data(), (DWORD)part.size());
        size_t mask = slots_.size() - 1, s = Hash(at, part) & mask;
        for (; slots_[s]; s = (s + 1) & mask) {
            uint32_t id = slots_[s];
            if (parent_[id] != at || (flags_[id] & kDead)) continue;
            DecodeLower(names_.data() + name_[id], name);
            if (name == part) break;
        }
        if (!slots_[s]) return kNone;
        at = slots_[s];
        a = b;
    }
    return at;
}

void FileIndex::Refresh(const std::vector<std::wstring>& folders, const std::atomic<bool>& cancel, std::vector<uint32_t>& changed) {
    struct Job { uint32_t id; std::wstring path; Listing now; };
    std::vector<Job> jobs;
    {
        std::unique_lock<std::shared_mutex> l(m_);
        if (slots_.empty()) Rehash();
        std::vector<uint32_t> ids;
        for (std::wstring f : folders) {
            uint32_t id;
            // One that is not known yet is found by reading the one above it.
            while ((id = Resolve(f)) == kNone && !IsRoot(f) && f.size() > root_.size()) f = ParentPath(f);
            if (id != kNone && !(flags_[id] & kLink)) ids.push_back(id);
        }
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        for (uint32_t id : ids) jobs.push_back({id, PathNow(id), {}});
    }
    size_t kept = 0;
    for (auto& j : jobs) {
        if (cancel) return;
        // Deleted, or not to be read: the folder above it tells.
        if (List(j.path, j.id == 0, j.now, cancel)) continue;
        if (&jobs[kept] != &j) jobs[kept] = std::move(j);
        ++kept;
    }
    jobs.resize(kept);
    if (jobs.empty()) return;

    std::vector<std::pair<uint32_t, std::wstring>> todo;
    {
        std::unique_lock<std::shared_mutex> l(m_);
        std::vector<uint8_t> wanted(name_.size());
        std::unordered_map<uint32_t, size_t> which;
        for (size_t i = 0; i < jobs.size(); ++i) { wanted[jobs[i].id] = 1; which[jobs[i].id] = i; }
        std::vector<std::vector<uint32_t>> had(jobs.size());
        for (uint32_t i = 1; i < parent_.size(); ++i)
            if (wanted[parent_[i]] && !(flags_[i] & kDead)) had[which[parent_[i]]].push_back(i);

        bool folderGone = false;
        auto kill = [&](uint32_t id) {
            flags_[id] |= kDead;
            --alive_;
            changed.push_back(id);
            folderGone = folderGone || (flags_[id] & kDir);
        };
        std::wstring name;
        for (size_t k = 0; k < jobs.size(); ++k) {
            Listing& now = jobs[k].now;
            std::unordered_map<std::string_view, uint32_t> old;
            for (uint32_t id : had[k]) old.emplace(names_.data() + name_[id], id);
            std::vector<size_t> add;
            for (size_t i = 0; i < now.rows.size(); ++i) {
                const auto& r = now.rows[i];
                auto f = old.find(now.Name(i));
                // A folder that became a file, or a link, is another item.
                if (f == old.end() || ((flags_[f->second] ^ r.flags) & (kDir | kLink))) { add.push_back(i); continue; }
                uint32_t id = f->second;
                time_[id] = r.time;
                created_[id] = r.created;
                sizeLow_[id] = (uint32_t)r.size;
                sizeHigh_[id] = (uint16_t)std::min(r.size >> 32, 0xFFFFull);
                flags_[id] = r.flags;
                old.erase(f);
            }
            for (auto& o : old) kill(o.second);
            old.clear();  // it points into names_, which moves now
            Room(add.size(), now.names.size());
            for (size_t i : add) {
                uint32_t id = Append(jobs[k].id, now, i);
                changed.push_back(id);
                if ((now.rows[i].flags & (kDir | kLink)) != kDir) continue;
                Decode(now.Name(i), name);
                todo.push_back({id, JoinPath(jobs[k].path, name)});
            }
        }
        if (folderGone)
            for (uint32_t i = 1; i < parent_.size(); ++i)
                if ((flags_[parent_[i]] & kDead) && !(flags_[i] & kDead)) kill(i);
        // Within a folder that has gone just now there is nothing to read.
        std::erase_if(todo, [&](auto& t) { return (flags_[t.first] & kDead) != 0; });
    }
    if (!todo.empty()) Scan(std::move(todo), nullptr, cancel, 1, &changed);
}

bool FileIndex::Freshen(uint32_t id, bool& gone) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    std::wstring path = Path(id);
    gone = false;
    if (!GetFileAttributesExW(ToApiPath(path).c_str(), GetFileExInfoStandard, &d)) {
        DWORD e = GetLastError();
        gone = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
        return false;
    }
    std::unique_lock<std::shared_mutex> l(m_);
    uint32_t t = Seconds(d.ftLastWriteTime), made = Seconds(d.ftCreationTime);
    uint16_t high = (uint16_t)std::min(d.nFileSizeHigh, (DWORD)0xFFFF);
    if (time_[id] == t && created_[id] == made && sizeLow_[id] == d.nFileSizeLow && sizeHigh_[id] == high) return false;
    time_[id] = t;
    created_[id] = made;
    sizeLow_[id] = d.nFileSizeLow;
    sizeHigh_[id] = high;
    return true;
}

// ---- Finding ----

bool FileIndex::Fits(uint32_t id, const NameFilter& name, FileKind kind, std::wstring& buffer) const {
    if (kind != FileKind::All && !(flags_[id] & kDir) != (kind != FileKind::Folders)) return false;
    if (name.empty() && (kind == FileKind::All || kind == FileKind::Folders)) return true;
    DecodeLower(names_.data() + name_[id], buffer);
    if (kind != FileKind::All && kind != FileKind::Folders && !OfKind(buffer, kind)) return false;
    return name.MatchLower(buffer);
}

bool FileIndex::Matches(uint32_t id, const NameFilter& name, FileKind kind) const {
    std::shared_lock<std::shared_mutex> l(m_);
    std::wstring buffer;
    return Fits(id, name, kind, buffer);
}

void FileIndex::Find(const NameFilter& name, FileKind kind, const std::atomic<bool>& cancel, size_t max, std::vector<uint32_t>& out,
                     unsigned long long& total) const {
    std::shared_lock<std::shared_mutex> lock(m_);
    constexpr size_t kPart = 32768;
    const size_t n = name_.size(), parts = (n + kPart - 1) / kPart;
    std::vector<std::vector<uint32_t>> found(parts);
    std::atomic<size_t> next{0};
    auto work = [&] {
        std::wstring buffer;
        for (size_t k; (k = next++) < parts && !cancel;)
            for (size_t i = std::max<size_t>(1, k * kPart), e = std::min(n, (k + 1) * kPart); i < e; ++i)
                if (!(flags_[i] & kDead) && Fits((uint32_t)i, name, kind, buffer)) found[k].push_back((uint32_t)i);
    };
    size_t helpers = std::min<size_t>(std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u), parts);
    std::vector<std::thread> pool;
    for (size_t i = 1; i < helpers; ++i) pool.emplace_back(work);
    work();
    for (auto& t : pool) t.join();
    if (cancel) return;
    for (auto& f : found) {
        total += f.size();
        size_t take = std::min(f.size(), max - std::min(max, out.size()));
        out.insert(out.end(), f.begin(), f.begin() + (ptrdiff_t)take);
    }
}

// ---- Items ----

std::wstring FileIndex::PathNow(uint32_t id) const {
    std::vector<uint32_t> up;
    for (; id; id = parent_[id]) up.push_back(id);
    std::wstring path = root_, name;
    for (size_t i = up.size(); i-- > 0;) {
        Decode(names_.data() + name_[up[i]], name);
        path = JoinPath(path, name);
    }
    return path;
}
std::wstring FileIndex::Path(uint32_t id) const {
    std::shared_lock<std::shared_mutex> l(m_);
    return PathNow(id);
}
std::wstring FileIndex::Dir(uint32_t id) const {
    std::shared_lock<std::shared_mutex> l(m_);
    return PathNow(parent_[id]);
}
uint32_t FileIndex::Folder(uint32_t id) const {
    std::shared_lock<std::shared_mutex> l(m_);
    return parent_[id];
}
bool FileIndex::Alive(uint32_t id) const {
    std::shared_lock<std::shared_mutex> l(m_);
    return !(flags_[id] & kDead);
}
Entry FileIndex::Get(uint32_t id) const {
    std::shared_lock<std::shared_mutex> l(m_);
    Entry e;
    Decode(names_.data() + name_[id], e.name);
    e.size = (unsigned long long)sizeHigh_[id] << 32 | sizeLow_[id];
    e.mtime = Time(time_[id]);
    e.ctime = Time(created_[id]);
    uint8_t f = flags_[id];
    e.attr = (f & kDir ? FILE_ATTRIBUTE_DIRECTORY : 0) | (f & kHidden ? FILE_ATTRIBUTE_HIDDEN : 0) | (f & kSystem ? FILE_ATTRIBUTE_SYSTEM : 0) |
             (f & kReadOnly ? FILE_ATTRIBUTE_READONLY : 0) | (f & kLink ? FILE_ATTRIBUTE_REPARSE_POINT : 0);
    return e;
}
void FileIndex::Numbers(Number what, const uint32_t* ids, size_t n, unsigned long long* out) const {
    std::shared_lock<std::shared_mutex> l(m_);
    for (size_t k = 0; k < n; ++k) {
        const uint32_t i = ids[k];
        out[k] = what == Number::Date ? time_[i] : what == Number::Created ? created_[i] : what == Number::Folder ? parent_[i]
               : flags_[i] & kDir ? 0 : ((unsigned long long)sizeHigh_[i] << 32 | sizeLow_[i]) + 1;
    }
}
void FileIndex::Names(const uint32_t* ids, size_t n, const std::function<void(size_t, const std::wstring&)>& take) const {
    std::shared_lock<std::shared_mutex> l(m_);
    std::wstring name;
    for (size_t k = 0; k < n; ++k) {
        Decode(names_.data() + name_[ids[k]], name);
        take(k, name);
    }
}
size_t FileIndex::Count() const {
    std::shared_lock<std::shared_mutex> l(m_);
    return alive_;
}
size_t FileIndex::Memory() const {
    std::shared_lock<std::shared_mutex> l(m_);
    return name_.capacity() * 4 + parent_.capacity() * 4 + time_.capacity() * 4 + created_.capacity() * 4 + sizeLow_.capacity() * 4 + sizeHigh_.capacity() * 2 + flags_.capacity() +
           names_.capacity() + slots_.capacity() * 4;
}

// ---- The file ----

namespace {
struct Header {
    char magic[8];
    uint32_t items, bytes;  // with the root; of the names
    unsigned long long stamp;
    uint32_t crc, zero;     // of everything after the header
};
constexpr char kMagic[8] = {'H', 'D', 'i', 'r', 'I', 'd', 'x', '2'};

bool WriteAll(HANDLE h, const void* p, size_t n) {
    for (const char* c = (const char*)p; n;) {
        DWORD part = (DWORD)std::min<size_t>(n, 1 << 24), done = 0;
        if (!WriteFile(h, c, part, &done, nullptr) || !done) return false;
        c += done;
        n -= done;
    }
    return true;
}
bool ReadAll(HANDLE h, void* p, size_t n) {
    for (char* c = (char*)p; n;) {
        DWORD part = (DWORD)std::min<size_t>(n, 1 << 24), done = 0;
        if (!ReadFile(h, c, part, &done, nullptr) || !done) return false;
        c += done;
        n -= done;
    }
    return true;
}
template <class T>
uint32_t Crc(uint32_t c, const std::vector<T>& v) { return (uint32_t)crc32_z(c, (const Bytef*)v.data(), v.size() * sizeof(T)); }
}  // namespace

bool FileIndex::Save(const std::wstring& file, unsigned long long stamp) const {
    std::shared_lock<std::shared_mutex> l(m_);
    FileIndex copy(root_);
    if (alive_ + 1 < name_.size()) {  // without what is gone
        size_t n = alive_ + 1;
        copy.name_.reserve(n);
        copy.parent_.reserve(n);
        copy.time_.reserve(n);
        copy.created_.reserve(n);
        copy.sizeLow_.reserve(n);
        copy.sizeHigh_.reserve(n);
        copy.flags_.reserve(n);
        copy.names_.reserve(names_.size());
        std::vector<uint32_t> moved(name_.size());
        for (uint32_t i = 1; i < name_.size(); ++i) {
            if (flags_[i] & kDead) continue;
            moved[i] = (uint32_t)copy.name_.size();
            const char* s = names_.data() + name_[i];
            copy.name_.push_back((uint32_t)copy.names_.size());
            copy.names_.insert(copy.names_.end(), s, s + strlen(s) + 1);
            copy.parent_.push_back(moved[parent_[i]]);
            copy.time_.push_back(time_[i]);
            copy.created_.push_back(created_[i]);
            copy.sizeLow_.push_back(sizeLow_[i]);
            copy.sizeHigh_.push_back(sizeHigh_[i]);
            copy.flags_.push_back(flags_[i]);
        }
        l.unlock();
    }
    const FileIndex& c = l.owns_lock() ? *this : copy;
    Header h{};
    memcpy(h.magic, kMagic, 8);
    h.items = (uint32_t)c.name_.size();
    h.bytes = (uint32_t)c.names_.size();
    h.stamp = stamp;
    h.crc = Crc(Crc(Crc(Crc(Crc(Crc(Crc(Crc(0, c.name_), c.parent_), c.time_), c.created_), c.sizeLow_), c.sizeHigh_), c.flags_), c.names_);

    std::wstring temp = file + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE f = CreateFileW(ToApiPath(temp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    auto put = [&](auto& v) { return WriteAll(f, v.data(), v.size() * sizeof v[0]); };
    bool ok = WriteAll(f, &h, sizeof h) && put(c.name_) && put(c.parent_) && put(c.time_) && put(c.created_) && put(c.sizeLow_) && put(c.sizeHigh_) && put(c.flags_) && put(c.names_);
    CloseHandle(f);
    ok = ok && MoveFileExW(ToApiPath(temp).c_str(), ToApiPath(file).c_str(), MOVEFILE_REPLACE_EXISTING);
    if (!ok) DeleteFileW(ToApiPath(temp).c_str());
    return ok;
}

std::shared_ptr<FileIndex> FileIndex::Load(const std::wstring& file, const std::wstring& root, unsigned long long& stamp) {
    HANDLE f = CreateFileW(ToApiPath(file).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return nullptr;
    auto x = std::make_shared<FileIndex>(root);
    Header h{};
    LARGE_INTEGER size{};
    const unsigned long long each = 5 * 4 + 2 + 1;
    bool ok = GetFileSizeEx(f, &size) && ReadAll(f, &h, sizeof h) && !memcmp(h.magic, kMagic, 8) && h.items && h.bytes &&
              (unsigned long long)size.QuadPart == sizeof h + h.items * each + h.bytes;
    auto get = [&](auto& v, size_t n) {
        v.resize(n);
        return ReadAll(f, v.data(), n * sizeof v[0]);
    };
    ok = ok && get(x->name_, h.items) && get(x->parent_, h.items) && get(x->time_, h.items) && get(x->created_, h.items) && get(x->sizeLow_, h.items) && get(x->sizeHigh_, h.items) &&
         get(x->flags_, h.items) && get(x->names_, h.bytes);
    CloseHandle(f);
    ok = ok && h.crc == Crc(Crc(Crc(Crc(Crc(Crc(Crc(Crc(0, x->name_), x->parent_), x->time_), x->created_), x->sizeLow_), x->sizeHigh_), x->flags_), x->names_);
    // Even a file with a right sum must not lead outside of the tables, or in circles.
    ok = ok && !x->names_.back() && (x->flags_[0] & kDir);
    for (uint32_t i = 1; ok && i < h.items; ++i) ok = x->name_[i] < h.bytes && x->parent_[i] < i && (x->flags_[x->parent_[i]] & kDir) && !(x->flags_[i] & kDead);
    if (!ok) return nullptr;
    x->alive_ = h.items - 1;
    stamp = h.stamp;
    return x;
}

}  // namespace core
