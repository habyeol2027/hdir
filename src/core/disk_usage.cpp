#include "core/disk_usage.h"

#include <algorithm>
#include <condition_variable>
#include <thread>

#include "core/path_util.h"
#include "core/zip.h"

namespace core {

std::wstring Usage::Path(int i) const {
    return dirs[i].parent < 0 ? dirs[i].name : JoinPath(Path(dirs[i].parent), dirs[i].name);
}

Usage MeasureUsage(const std::wstring& folder, UsageProgress& p) {
    Usage u;
    u.dirs.emplace_back();
    u.dirs[0].name = folder;
    struct Task { int id; std::wstring path; };
    std::vector<Task> todo{{0, folder}};
    std::mutex m;
    std::condition_variable more;
    int working = 0;

    auto work = [&] {
        std::unique_lock<std::mutex> l(m);
        for (;;) {
            more.wait(l, [&] { return !todo.empty() || !working || p.cancel; });
            if (p.cancel || todo.empty()) break;
            Task t = std::move(todo.back());  // depth first keeps the list short
            todo.pop_back();
            ++working;
            l.unlock();

            UsageDir sum;
            std::vector<UsageDir> kids;
            WIN32_FIND_DATAW f;
            HANDLE h = FindFirstFileExW(ToApiPath(JoinPath(t.path, L"*")).c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr,
                                        FIND_FIRST_EX_LARGE_FETCH);
            if (h == INVALID_HANDLE_VALUE) {
                sum.unreadable = GetLastError() != ERROR_FILE_NOT_FOUND;
            } else {
                do {
                    if (!wcscmp(f.cFileName, L".") || !wcscmp(f.cFileName, L"..")) continue;
                    if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                        if ((f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(f.dwReserved0)) continue;
                        UsageDir k;
                        k.name = f.cFileName;
                        k.parent = t.id;
                        k.mtime = f.ftLastWriteTime;
                        kids.push_back(std::move(k));
                    } else {
                        sum.size += (unsigned long long)f.nFileSizeHigh << 32 | f.nFileSizeLow;
                        ++sum.files;
                    }
                } while (!p.cancel && FindNextFileW(h, &f));
                FindClose(h);
            }
            p.files += sum.files;
            p.bytes += sum.size;
            { std::lock_guard<std::mutex> g(p.m); p.dir = t.path; }

            l.lock();
            auto& d = u.dirs[t.id];
            d.size = sum.size;
            d.files = sum.files;
            d.unreadable = sum.unreadable;
            for (auto& k : kids) {
                int id = (int)u.dirs.size();
                k.next = u.dirs[t.id].child;
                u.dirs[t.id].child = id;
                todo.push_back({id, JoinPath(t.path, k.name)});
                u.dirs.push_back(std::move(k));
            }
            --working;
            more.notify_all();
        }
        more.notify_all();
    };
    std::vector<std::thread> pool;
    for (unsigned i = 0, n = std::clamp(std::thread::hardware_concurrency(), 2u, 8u); i < n; ++i) pool.emplace_back(work);
    for (auto& t : pool) t.join();

    for (size_t i = u.dirs.size(); i-- > 0;) {
        u.unreadable += u.dirs[i].unreadable;
        if (!i) break;
        auto& up = u.dirs[u.dirs[i].parent];
        up.size += u.dirs[i].size;
        up.files += u.dirs[i].files;
        up.dirs += u.dirs[i].dirs + 1;
    }
    return u;
}

FolderTotal MeasureFolder(const std::wstring& path, UsageProgress& p) {
    FolderTotal t;
    std::wstring zip, inner;
    if (SplitArchive(path, zip, inner)) {
        auto z = OpenZip(zip, &t.error, &p.cancel);
        if (!z) return t;
        for (auto& e : z->entries) {
            if (e.dir || (!inner.empty() && (e.path.size() <= inner.size() || e.path[inner.size()] != L'\\' ||
                                             !SamePath(e.path.substr(0, inner.size()), inner))))
                continue;
            t.size += e.size;
            ++t.files;
        }
        return t;
    }
    Usage u = MeasureUsage(path, p);
    if (p.cancel) t.error = ERROR_CANCELLED;
    else if (u.dirs[0].unreadable) t.error = ERROR_ACCESS_DENIED;
    t.size = u.dirs[0].size;
    t.files = u.dirs[0].files;
    t.unreadable = u.unreadable;
    return t;
}

}  // namespace core
