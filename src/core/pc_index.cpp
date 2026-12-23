#include "core/pc_index.h"

#include <winioctl.h>

#include <algorithm>
#include <condition_variable>
#include <random>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

#include "core/path_util.h"

namespace core {
namespace {

constexpr size_t kMaxDirty = 4000;  // folders with changes that are remembered; with more of them the drive is read again

bool OnUsb(wchar_t letter) {  // true when in doubt
    wchar_t name[] = L"\\\\.\\C:";
    name[4] = letter;
    HANDLE h = CreateFileW(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;
    STORAGE_PROPERTY_QUERY q{};
    q.PropertyId = StorageDeviceProperty;
    q.QueryType = PropertyStandardQuery;
    alignas(STORAGE_DEVICE_DESCRIPTOR) char out[1024]{};
    DWORD n = 0;
    bool ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, out, sizeof out, &n, nullptr);
    CloseHandle(h);
    auto* d = (STORAGE_DEVICE_DESCRIPTOR*)out;
    // A Storage Space or a virtual disk does not always answer; those cannot be pulled out.
    return ok && (d->BusType == BusTypeUsb || d->BusType == BusType1394 || d->BusType == BusTypeSd || d->BusType == BusTypeMmc || d->RemovableMedia);
}

unsigned long long Random() {
    std::random_device r;
    return ((unsigned long long)r() << 32 | r()) | 1;
}

}  // namespace

std::vector<PcDrive> PcDrives(bool network) {
    std::vector<PcDrive> v;
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask >> i & 1)) continue;
        PcDrive d;
        d.root = {(wchar_t)(L'A' + i), L':', L'\\'};
        UINT type = GetDriveTypeW(d.root.c_str());
        d.network = type == DRIVE_REMOTE;
        if (d.network ? !network : type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        wchar_t target[MAX_PATH]{};
        if (!d.network && QueryDosDeviceW(d.root.substr(0, 2).c_str(), target, MAX_PATH) && !wcsncmp(target, L"\\??\\", 4)) continue;  // "subst": a folder of another drive
        if (!GetVolumeInformationW(d.root.c_str(), nullptr, 0, &d.serial, nullptr, nullptr, nullptr, 0)) continue;  // no card in the reader, or locked
        d.watch = !d.network && type == DRIVE_FIXED && !OnUsb(d.root[0]);
        v.push_back(d);
    }
    return v;
}

struct PcIndex::Impl {
    struct Drive : PcDrive {
        std::shared_ptr<FileIndex> index;  // null while it is not in memory
        std::shared_ptr<FileIndex> next;   // being read, to replace it
        bool whole = false;                // index has been read to its end
        bool sure = false;                 // it was read since the program started, and every change since then is known
        bool failed = false;               // could not be read; tried again after the next Open
        bool unsaved = false;
        unsigned long long stamp = 0;      // of the file as it was saved or loaded last
        std::set<std::wstring> dirty;      // folders with changes, not yet in index
        std::set<std::wstring> later;      // and not yet in next
        bool lost = false;                 // more changes than could be remembered
        ULONGLONG lostAt = 0;
        // Of the watcher.
        HANDLE dir = INVALID_HANDLE_VALUE;
        OVERLAPPED io{};
        bool pending = false;              // Windows still has a request with io and buffer, even after dir was closed
        std::vector<DWORD> buffer;
    };
    using DrivePtr = std::shared_ptr<Drive>;

    std::wstring folder;
    std::function<std::vector<PcDrive>(bool)> list;

    std::mutex m;  // guards everything below; never held while the disk is read
    std::condition_variable wakeKeeper, wakeFinder, idle;
    std::vector<DrivePtr> drives;
    bool open = false, network = false, stop = false, asked = false, refind = false, relist = false, listed = false;
    std::atomic<bool> quit{false};
    std::function<void(bool)> told;
    PcQuery query;
    unsigned run = 0;
    std::shared_ptr<const PcResult> result = std::make_shared<PcResult>();
    struct Fresh { std::shared_ptr<const PcResult> r; std::vector<uint32_t> rows; };
    std::vector<Fresh> fresh;

    DrivePtr building;  // the one that is being read
    std::unique_ptr<IndexProgress> progress;
    std::thread builder;
    bool built = false, buildOk = false;
    unsigned long long buildSeen = 0;

    std::thread keeper, finder, watcher;
    HANDLE port = nullptr;
    std::atomic<bool> cancelFind{false};

    void Tell(bool changedResult) {  // told must not call back while m is held
        std::function<void(bool)> f;
        { std::lock_guard<std::mutex> l(m); f = told; }
        if (f) f(changedResult);
    }
    std::wstring FileOf(const PcDrive& d) const {
        wchar_t name[32];
        swprintf(name, 32, L"%c-%08X.idx", d.root.empty() ? L'_' : d.root[0], (unsigned)d.serial);
        return JoinPath(folder, name);
    }

    // ---- Watching ----

    static constexpr DWORD kWatched = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME;

    bool Listen(Drive& d) {
        d.io = {};
        return d.pending = ReadDirectoryChangesW(d.dir, d.buffer.data(), (DWORD)(d.buffer.size() * 4), TRUE, kWatched, nullptr, &d.io, nullptr) != 0;
    }
    void StartWatch(const DrivePtr& d) {  // with m held, before the first folder is read
        if (!d->watch || d->dir != INVALID_HANDLE_VALUE) return;
        d->dir = CreateFileW(d->root.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (d->dir == INVALID_HANDLE_VALUE) { d->watch = false; return; }
        d->buffer.resize(64 * 1024);  // 256 KB
        if (!CreateIoCompletionPort(d->dir, port, (ULONG_PTR)d.get(), 0) || !Listen(*d)) {
            CloseHandle(d->dir);
            d->dir = INVALID_HANDLE_VALUE;
            d->watch = false;
        }
    }
    static void Lose(Drive& d) {
        d.lost = true;
        d.lostAt = GetTickCount64();
        d.dirty.clear();
    }
    void Note(Drive& d, std::wstring dir) {  // with m held
        if (d.lost) return;
        if (d.dirty.size() >= kMaxDirty) {
            Lose(d);
            return;
        }
        d.dirty.insert(std::move(dir));
    }
    void Watch() {
        for (;;) {
            DWORD bytes = 0;
            ULONG_PTR key = 0;
            OVERLAPPED* io = nullptr;
            bool ok = GetQueuedCompletionStatus(port, &bytes, &key, &io, INFINITE);
            DWORD error = ok ? 0 : GetLastError();
            std::lock_guard<std::mutex> l(m);
            auto is = [&](auto& d) { return d.get() == (Drive*)key; };
            std::erase_if(gone, is);
            auto at = std::find_if(drives.begin(), drives.end(), is);
            if (at != drives.end()) (*at)->pending = false;
            // At the end every request has to come back first, or Windows would write into freed memory.
            if (stop && gone.empty() && std::none_of(drives.begin(), drives.end(), [](auto& d) { return d->pending; })) return;
            if (at == drives.end()) continue;
            Drive& d = **at;
            if (d.dir == INVALID_HANDLE_VALUE) continue;
            if (!ok && error != ERROR_NOTIFY_ENUM_DIR) {  // the drive has gone
                CloseHandle(d.dir);
                d.dir = INVALID_HANDLE_VALUE;
                d.watch = d.sure = false;
                continue;
            }
            if (!ok || !bytes) {
                Lose(d);  // too much at once
            } else {
                for (const char* p = (const char*)d.buffer.data();;) {
                    auto* n = (const FILE_NOTIFY_INFORMATION*)p;
                    std::wstring name(n->FileName, n->FileNameLength / 2);
                    size_t cut = name.rfind(L'\\');
                    Note(d, cut == std::wstring::npos ? d.root : JoinPath(d.root, name.substr(0, cut)));
                    if (!n->NextEntryOffset) break;
                    p += n->NextEntryOffset;
                }
            }
            if (!Listen(d)) {
                CloseHandle(d.dir);
                d.dir = INVALID_HANDLE_VALUE;
                d.watch = d.sure = false;
            }
        }
    }

    // ---- Keeping ----

    void UpdateDrives() {
        bool net;
        { std::lock_guard<std::mutex> l(m); net = network; }
        auto now = list(net);  // may wait for a slow drive
        std::lock_guard<std::mutex> l(m);
        size_t before = drives.size();
        std::erase_if(drives, [&](const DrivePtr& d) {
            bool there = std::any_of(now.begin(), now.end(), [&](auto& n) { return n.root == d->root && n.serial == d->serial; });
            if (there || d == building) return false;  // the reading of that one ends by itself
            if (d->dir != INVALID_HANDLE_VALUE) CloseHandle(d->dir);
            if (d->pending) gone.push_back(d);
            d->dir = INVALID_HANDLE_VALUE;
            return true;
        });
        bool changed = before != drives.size();
        listed = true;
        for (auto& n : now) {
            if (std::any_of(drives.begin(), drives.end(), [&](auto& d) { return d->root == n.root && d->serial == n.serial; })) continue;
            auto d = std::make_shared<Drive>();
            (PcDrive&)*d = n;
            drives.push_back(d);
            changed = true;
        }
        if (changed) {
            std::sort(drives.begin(), drives.end(), [](auto& a, auto& b) { return a->network != b->network ? b->network : a->root < b->root; });
            refind = true;
        }
    }
    std::vector<DrivePtr> gone;  // drives that are no longer there, until Windows has given back their buffers

    void Load(const DrivePtr& d) {
        { std::lock_guard<std::mutex> l(m); StartWatch(d); }
        unsigned long long stamp = 0;
        auto x = FileIndex::Load(FileOf(*d), d->root, stamp);
        std::lock_guard<std::mutex> l(m);
        d->whole = x != nullptr;
        if (!x || stamp != d->stamp || !d->watch) d->sure = false;  // another HDir has saved it, perhaps
        d->stamp = stamp;
        d->index = x ? x : std::make_shared<FileIndex>(d->root);
        d->unsaved = false;
        refind = true;
    }
    void Save(const DrivePtr& d) {
        std::shared_ptr<FileIndex> x;
        { std::lock_guard<std::mutex> l(m); x = d->index; d->unsaved = false; }
        CreateDirectoryW(folder.c_str(), nullptr);
        unsigned long long stamp = Random();
        bool ok = x->Save(FileOf(*d), stamp);
        std::lock_guard<std::mutex> l(m);
        d->stamp = ok ? stamp : 0;
        if (!ok) d->sure = false;
    }

    void StartBuild(const DrivePtr& d) {
        std::lock_guard<std::mutex> l(m);
        StartWatch(d);
        d->lost = false;
        d->later.clear();
        if (d->whole) d->next = std::make_shared<FileIndex>(d->root);
        else {
            if (d->index->Count()) d->index = std::make_shared<FileIndex>(d->root);  // from a try before
            d->dirty.clear();  // all of them are read now
        }
        building = d;
        built = false;
        buildSeen = 0;
        progress = std::make_unique<IndexProgress>();
        auto x = d->next ? d->next : d->index;
        // The first time somebody waits for it. Later on it should not be noticed.
        int threads = d->next || d->network ? 2 : 4;
        builder = std::thread([this, x, threads, p = progress.get()] {
            bool ok = x->Build(*p, threads);
            // A drive that was pulled out in the meantime looks like one with empty folders.
            ok = ok && GetFileAttributesW(x->root().c_str()) != INVALID_FILE_ATTRIBUTES;
            std::lock_guard<std::mutex> l(m);
            built = true;
            buildOk = ok;
            wakeKeeper.notify_all();
        });
    }
    void EndBuild() {
        builder.join();
        DrivePtr d;
        std::shared_ptr<FileIndex> next;
        std::vector<std::wstring> later;
        bool ok;
        {
            std::lock_guard<std::mutex> l(m);
            d = building;
            ok = buildOk;
            next = d->next;
            later.assign(d->later.begin(), d->later.end());
            d->later.clear();
        }
        std::vector<uint32_t> changed;
        if (ok && next && !later.empty()) next->Refresh(later, quit, changed);
        {
            std::lock_guard<std::mutex> l(m);
            if (ok && next) d->index = next;
            d->next = nullptr;
            if (ok) d->whole = d->sure = true;
            else if (!quit) d->failed = true;
            building = nullptr;
            progress = nullptr;
            refind = true;
        }
        if (ok) Save(d);
        Tell(false);
    }

    // Brings what was noticed into the list. A drive that is read for the first time gets it afterwards.
    void Apply(const DrivePtr& d) {
        std::vector<std::wstring> v;
        std::shared_ptr<FileIndex> x;
        PcQuery q;
        {
            std::lock_guard<std::mutex> l(m);
            if (!d->whole || !d->index || d->dirty.empty()) return;
            v.assign(d->dirty.begin(), d->dirty.end());
            d->dirty.clear();
            if (d->next) d->later.insert(v.begin(), v.end());
            x = d->index;
            q = query;
        }
        std::vector<uint32_t> changed;
        x->Refresh(v, quit, changed);
        if (changed.empty()) return;
        NameFilter name(q.name);
        bool seen = !q.empty() && std::any_of(changed.begin(), changed.end(), [&](uint32_t id) { return x->Matches(id, name, q.kind); });
        std::lock_guard<std::mutex> l(m);
        d->unsaved = true;
        if (seen) refind = true;
    }

    void Keep() {
        ULONGLONG looked = 0, applied = 0;
        std::unique_lock<std::mutex> l(m);
        while (!stop) {
            bool was = open;
            l.unlock();
            ULONGLONG now = GetTickCount64();
            bool again;
            { std::lock_guard<std::mutex> g(m); again = std::exchange(relist, false); }
            if (was && (again || now - looked > 3000)) { UpdateDrives(); looked = GetTickCount64(); }

            bool done;
            { std::lock_guard<std::mutex> g(m); done = building && built; }
            if (done) EndBuild();

            std::vector<DrivePtr> all;
            { std::lock_guard<std::mutex> g(m); all = drives; }
            bool apply = now - applied >= 1000;
            if (apply) applied = now;
            for (auto& d : all) {
                bool load, save, drop;
                {
                    std::lock_guard<std::mutex> g(m);
                    load = open && !d->index;
                    drop = !open && d->index && d != building;
                    save = drop && d->unsaved && d->whole;
                }
                if (load) Load(d);
                if (apply || load || drop) if (open || save) Apply(d);
                if (save) Save(d);
                if (drop) {
                    std::lock_guard<std::mutex> g(m);
                    if (!open && !d->unsaved) d->index = nullptr;
                }
            }
            DrivePtr build;
            unsigned long long items = 0;
            {
                std::lock_guard<std::mutex> g(m);
                if (open && !building)
                    for (auto& d : drives)
                        if (d->index && !d->failed && (!d->whole || !d->sure || (d->lost && now - d->lostAt > 5000 && now > d->lostAt))) { build = d; break; }
                if (building && !building->next) items = progress->items;
                if (items > buildSeen && !query.empty()) { buildSeen = items; refind = true; }  // more to be found
            }
            if (build) StartBuild(build);
            bool find, reading;
            {
                std::lock_guard<std::mutex> g(m);
                find = std::exchange(refind, false) && open;
                if (find) asked = true;
                reading = building != nullptr;
                if (!open && !building && std::none_of(drives.begin(), drives.end(), [](auto& d) { return d->index != nullptr; })) {
                    result = std::make_shared<PcResult>();
                    idle.notify_all();
                }
            }
            if (find) wakeFinder.notify_all();
            if (reading || build) Tell(false);

            l.lock();
            if (stop) break;
            // Nothing to do while it is closed: what the watcher notes waits for the next Open.
            bool sleep = !open && !building && std::none_of(drives.begin(), drives.end(), [](auto& d) { return d->index != nullptr; });
            if (sleep) wakeKeeper.wait(l, [&] { return stop || open; });
            else if (!relist && !(building && built)) wakeKeeper.wait_for(l, std::chrono::milliseconds(building && !building->next ? 700 : 500));
        }
        l.unlock();
        if (builder.joinable()) {
            if (progress) progress->cancel = true;
            builder.join();
        }
    }

    // ---- Finding ----

    static void InParallel(size_t n, const std::function<void(size_t, size_t)>& f) {
        size_t threads = n < 4000 ? 1 : std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u), part = (n + threads - 1) / threads;
        std::vector<std::thread> pool;
        for (size_t i = 1; i < threads; ++i) pool.emplace_back(f, std::min(n, i * part), std::min(n, (i + 1) * part));
        f(0, std::min(n, part));
        for (auto& t : pool) t.join();
    }

    void Sort(PcResult& r, const PcQuery& q) {
        struct Row { PcResult::Hit hit; std::string key; unsigned long long first = 0; };
        std::vector<Row> rows(r.hits.size());
        InParallel(rows.size(), [&](size_t a, size_t b) {
            for (size_t i = a; i < b && !cancelFind; ++i) {
                rows[i].hit = r.hits[i];
                Entry e = r.Get(i);
                rows[i].key = SortKey(e.name);
                if (q.sort == PcSort::Size) rows[i].first = e.isDir() ? 0 : e.size + 1;
                if (q.sort == PcSort::Date) rows[i].first = (unsigned long long)e.mtime.dwHighDateTime << 32 | e.mtime.dwLowDateTime;
            }
        });
        if (q.sort == PcSort::Folder) {  // each folder once
            std::unordered_map<unsigned long long, unsigned long long> place;
            auto folderOf = [&](const Row& w) { return (unsigned long long)w.hit.drive << 32 | r.drives[w.hit.drive]->Folder(w.hit.id); };
            std::vector<std::pair<std::string, unsigned long long>> dirs;
            for (auto& w : rows) if (place.emplace(folderOf(w), 0).second) dirs.push_back({SortKey(r.drives[w.hit.drive]->Dir(w.hit.id)), folderOf(w)});
            std::sort(dirs.begin(), dirs.end());
            for (size_t i = 0; i < dirs.size(); ++i) place[dirs[i].second] = i;
            for (auto& w : rows) w.first = place[folderOf(w)];
        }
        if (cancelFind) return;
        std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
            if (a.first != b.first) return q.desc ? a.first > b.first : a.first < b.first;
            int c = a.key.compare(b.key);
            if (c) return q.desc && q.sort == PcSort::Name ? c > 0 : c < 0;
            return a.hit.drive != b.hit.drive ? a.hit.drive < b.hit.drive : a.hit.id < b.hit.id;
        });
        for (size_t i = 0; i < rows.size(); ++i) r.hits[i] = rows[i].hit;
    }

    void Seek() {
        std::unique_lock<std::mutex> l(m);
        for (;;) {
            wakeFinder.wait(l, [&] { return stop || asked || !fresh.empty(); });
            if (stop) return;
            if (asked) {
                asked = false;
                cancelFind = false;
                PcQuery q = query;
                auto r = std::make_shared<PcResult>();
                r->run = run;
                for (auto& d : drives)
                    if (d->index && (q.drive.empty() || q.drive == d->root)) r->drives.push_back(d->index);
                l.unlock();
                if (!q.empty()) {
                    NameFilter name(q.name);
                    std::vector<uint32_t> ids;
                    for (size_t i = 0; i < r->drives.size() && !cancelFind; ++i) {
                        ids.clear();
                        r->drives[i]->Find(name, q.kind, cancelFind, kPcMax - r->hits.size(), ids, r->total);
                        for (uint32_t id : ids) r->hits.push_back({(uint32_t)i, id});
                    }
                    if (!cancelFind) Sort(*r, q);
                }
                l.lock();
                if (cancelFind || !open) continue;  // another question came in the meantime
                result = r;
                l.unlock();
                Tell(true);
                l.lock();
                continue;
            }
            Fresh f = std::move(fresh.back());
            fresh.pop_back();
            l.unlock();
            bool changed = false;
            std::vector<std::wstring> missing;
            for (uint32_t row : f.rows) {
                if (row >= f.r->hits.size() || quit) break;
                auto h = f.r->hits[row];
                bool gone = false;
                changed = f.r->drives[h.drive]->Freshen(h.id, gone) || changed;
                if (gone) missing.push_back(f.r->Dir(row));
            }
            if (changed) Tell(false);
            l.lock();
            NoteAll(missing);
        }
    }
    void NoteAll(const std::vector<std::wstring>& folders) {  // with m held
        for (auto& f : folders)
            for (auto& d : drives)
                if (f.size() >= d->root.size() && !_wcsnicmp(f.c_str(), d->root.c_str(), d->root.size())) { Note(*d, f); break; }
    }
};

PcIndex::PcIndex(std::wstring folder, std::function<std::vector<PcDrive>(bool)> drives) : p_(std::make_unique<Impl>()) {
    p_->folder = std::move(folder);
    p_->list = std::move(drives);
}

PcIndex::~PcIndex() {
    Impl& i = *p_;
    if (!i.keeper.joinable()) return;
    {
        std::lock_guard<std::mutex> l(i.m);
        i.stop = true;
        i.quit = i.cancelFind = true;
        i.told = nullptr;
        if (i.progress) i.progress->cancel = true;
    }
    i.wakeKeeper.notify_all();
    i.wakeFinder.notify_all();
    i.keeper.join();
    i.finder.join();
    {
        std::lock_guard<std::mutex> l(i.m);
        for (auto& d : i.drives) {
            if (d->dir != INVALID_HANDLE_VALUE) CloseHandle(d->dir);  // ends its request
            d->dir = INVALID_HANDLE_VALUE;
        }
    }
    PostQueuedCompletionStatus(i.port, 0, 0, nullptr);
    i.watcher.join();
    CloseHandle(i.port);
}

void PcIndex::Open(bool network, std::function<void(bool)> told) {
    Impl& i = *p_;
    std::lock_guard<std::mutex> l(i.m);
    if (!i.keeper.joinable()) {
        i.port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
        i.keeper = std::thread([&i] { i.Keep(); });
        i.finder = std::thread([&i] { i.Seek(); });
        i.watcher = std::thread([&i] { i.Watch(); });
    }
    if (!i.open)
        for (auto& d : i.drives) {
            d->failed = false;
            if (!d->watch) d->sure = false;
        }
    i.open = i.relist = true;
    i.network = network;
    i.told = std::move(told);
    i.wakeKeeper.notify_all();
}

void PcIndex::Close() {
    std::lock_guard<std::mutex> l(p_->m);
    p_->open = false;
    p_->told = nullptr;
    p_->query = {};
    p_->fresh.clear();
    p_->cancelFind = true;
    p_->wakeKeeper.notify_all();
}

unsigned PcIndex::Ask(const PcQuery& q) {
    std::lock_guard<std::mutex> l(p_->m);
    p_->query = q;
    p_->asked = true;
    p_->cancelFind = true;
    p_->wakeFinder.notify_all();
    return ++p_->run;
}

std::shared_ptr<const PcResult> PcIndex::Result() {
    std::lock_guard<std::mutex> l(p_->m);
    return p_->result;
}

PcState PcIndex::State() {
    std::vector<std::shared_ptr<FileIndex>> v;
    PcState s;
    {
        std::lock_guard<std::mutex> l(p_->m);
        for (auto& d : p_->drives) {
            if (d->index) v.push_back(d->index);
            if (d->next) v.push_back(d->next);
            // Before the first one is read as well, so that nobody takes an empty list for the whole one.
            if (!d->failed && !d->whole) s.phase = PcState::Reading;
        }
        if (!p_->listed) s.phase = PcState::Reading;
        if (p_->building && s.phase == PcState::Ready) s.phase = PcState::Checking;
        if (p_->progress) { std::lock_guard<std::mutex> g(p_->progress->m); s.dir = p_->progress->dir; }
    }
    for (auto& x : v) s.memory += x->Memory();
    {
        std::lock_guard<std::mutex> l(p_->m);
        v.clear();
        for (auto& d : p_->drives) if (d->index) v.push_back(d->index);
    }
    for (auto& x : v) s.items += x->Count();
    return s;
}

void PcIndex::Again() {
    std::lock_guard<std::mutex> l(p_->m);
    for (auto& d : p_->drives) {
        d->failed = false;
        if (d != p_->building) d->sure = false;
    }
    p_->relist = true;
    p_->wakeKeeper.notify_all();
}

void PcIndex::Changed(const std::vector<std::wstring>& folders) {
    std::lock_guard<std::mutex> l(p_->m);
    p_->NoteAll(folders);
}

void PcIndex::Freshen(std::shared_ptr<const PcResult> r, std::vector<uint32_t> rows) {
    std::lock_guard<std::mutex> l(p_->m);
    if (!p_->open) return;
    p_->fresh.push_back({std::move(r), std::move(rows)});
    p_->wakeFinder.notify_all();
}

static std::vector<std::wstring> FilesIn(const std::wstring& folder, unsigned long long* size) {
    std::vector<std::wstring> v;
    for (auto* pattern : {L"*.idx", L"*.idx.*.tmp"}) {
        WIN32_FIND_DATAW f;
        HANDLE h = FindFirstFileW(ToApiPath(JoinPath(folder, pattern)).c_str(), &f);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            v.push_back(JoinPath(folder, f.cFileName));
            if (size) *size += (unsigned long long)f.nFileSizeHigh << 32 | f.nFileSizeLow;
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    return v;
}

unsigned long long PcIndex::Stored() const {
    unsigned long long n = 0;
    FilesIn(p_->folder, &n);
    return n;
}

bool PcIndex::Clear() {
    Impl& i = *p_;
    std::unique_lock<std::mutex> l(i.m);
    if (i.open) return false;
    if (i.keeper.joinable()) {
        if (i.progress) i.progress->cancel = true;
        i.wakeKeeper.notify_all();
        bool quiet = i.idle.wait_for(l, std::chrono::seconds(10), [&] {
            return !i.building && std::none_of(i.drives.begin(), i.drives.end(), [](auto& d) { return d->index != nullptr; });
        });
        if (!quiet) return false;
        for (auto& d : i.drives) {
            d->whole = d->sure = d->lost = false;
            d->dirty.clear();
        }
    }
    bool ok = true;
    for (auto& f : FilesIn(i.folder, nullptr)) ok = DeleteFileW(ToApiPath(f).c_str()) && ok;
    RemoveDirectoryW(ToApiPath(i.folder).c_str());  // when nothing else is in it
    return ok;
}

}  // namespace core
