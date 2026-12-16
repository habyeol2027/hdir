#include "ui/thumbs.h"

#include <objbase.h>
#include <shlobj.h>

#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace ui {
namespace {

constexpr size_t kLimit = 96u << 20;  // bytes; only what is on the screen may exceed it
constexpr int kWorkers = 4;

struct Job { std::wstring key, path; int px; bool cloud, program; };
struct Held { Thumb t; unsigned long long used = 0; size_t bytes = 0; };

struct State {
    std::mutex lock;
    std::map<std::wstring, Held> held;
    std::map<HWND, std::deque<Job>> queue;
    std::map<HWND, std::set<std::wstring>> shown;
    std::set<std::wstring> busy;
    size_t bytes = 0;
    unsigned long long clock = 0;
    int workers = 0;
};
State& St() {
    static State* s = new State;  // never destroyed: a worker may still run while the program ends
    return *s;
}

// Into a bitmap of our own. Windows may hand out one whose alpha was never set, or not multiplied in.
Thumb Own(HBITMAP from) {
    Thumb t;
    BITMAP b{};
    if (!GetObjectW(from, sizeof b, &b) || b.bmWidth <= 0 || b.bmHeight == 0) return t;
    int w = b.bmWidth, h = std::abs(b.bmHeight);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP own = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!own) return t;
    HDC dc = GetDC(nullptr);
    int got = GetDIBits(dc, from, 0, h, bits, &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (got != h) { DeleteObject(own); return t; }
    auto* p = (unsigned*)bits;
    size_t n = (size_t)w * h;
    bool alpha = false;
    for (size_t i = 0; i < n && !alpha; ++i) alpha = p[i] >> 24;
    if (!alpha || b.bmBitsPixel < 32) for (size_t i = 0; i < n; ++i) p[i] |= 0xFF000000;
    else {
        auto over = [](unsigned c) { unsigned a = (c >> 24) + 2; return (c & 255) > a || (c >> 8 & 255) > a || (c >> 16 & 255) > a; };
        if (std::any_of(p, p + n, over))
            for (size_t i = 0; i < n; ++i) {
                unsigned c = p[i], a = c >> 24;
                p[i] = a << 24 | (c >> 16 & 255) * a / 255 << 16 | (c >> 8 & 255) * a / 255 << 8 | (c & 255) * a / 255;
            }
    }
    t.bmp = own;
    t.w = w;
    t.h = h;
    return t;
}

Thumb Load(const Job& j) {
    IShellItemImageFactory* f = nullptr;
    HBITMAP b = nullptr;
    if (FAILED(SHCreateItemFromParsingName(j.path.c_str(), nullptr, __uuidof(IShellItemImageFactory), (void**)&f))) return {};
    int flags = j.program ? SIIGBF_ICONONLY : SIIGBF_THUMBNAILONLY;
    if (j.cloud) flags |= SIIGBF_INCACHEONLY;  // looking at a folder must not download it
    HRESULT r = f->GetImage({j.px, j.px}, (SIIGBF)flags, &b);
    f->Release();
    if (FAILED(r) || !b) return {};
    Thumb t = Own(b);
    DeleteObject(b);
    return t;
}

void Work() {
    State& s = St();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::unique_lock<std::mutex> l(s.lock);
    for (;;) {
        Job j;
        for (auto& [owner, q] : s.queue)
            if (!q.empty()) { j = std::move(q.front()); q.pop_front(); break; }
        if (j.key.empty()) break;
        if (s.held.count(j.key) || !s.busy.insert(j.key).second) continue;
        l.unlock();
        Thumb t = Load(j);
        l.lock();
        s.busy.erase(j.key);
        Held h{t, ++s.clock, 300 + (size_t)t.w * t.h * 4};
        s.bytes += h.bytes;
        s.held[j.key] = h;
        for (auto& [owner, keys] : s.shown) if (keys.count(j.key)) PostMessageW(owner, WM_THUMB, 0, 0);
    }
    --s.workers;
    l.unlock();
    if (SUCCEEDED(com)) CoUninitialize();
}

bool IsProgram(const core::Entry& e) {  // each has an icon of its own
    for (auto* x : {L".exe", L".lnk", L".ico", L".scr", L".url", L".cur"}) if (!_wcsicmp(e.ext(), x)) return true;
    return false;
}

}  // namespace

std::vector<const Thumb*> WantThumbs(HWND owner, const std::vector<ThumbWish>& wishes, int px) {
    State& s = St();
    std::vector<const Thumb*> out(wishes.size());
    std::lock_guard<std::mutex> l(s.lock);
    auto& q = s.queue[owner];
    auto& shown = s.shown[owner];
    q.clear();
    shown.clear();
    ++s.clock;
    for (size_t i = 0; i < wishes.size(); ++i) {
        const core::Entry& e = *wishes[i].e;
        std::wstring key = wishes[i].path + L"|" + std::to_wstring(e.size) + L"|" + std::to_wstring(e.mtime.dwHighDateTime) + L"|" +
                           std::to_wstring(e.mtime.dwLowDateTime) + L"|" + std::to_wstring(px);
        auto it = s.held.find(key);
        if (it != s.held.end()) {
            it->second.used = s.clock;
            out[i] = &it->second.t;
        } else {
            const DWORD cloud = FILE_ATTRIBUTE_OFFLINE | 0x00040000 | 0x00400000;  // RECALL_ON_OPEN, RECALL_ON_DATA_ACCESS
            q.push_back({key, wishes[i].path, px, (e.attr & cloud) != 0, IsProgram(e)});
        }
        shown.insert(std::move(key));
    }
    while (s.bytes > kLimit) {
        auto old = s.held.end();
        for (auto i = s.held.begin(); i != s.held.end(); ++i) {
            if (old != s.held.end() && i->second.used >= old->second.used) continue;
            bool seen = false;
            for (auto& [w, keys] : s.shown) seen = seen || keys.count(i->first);
            if (!seen) old = i;
        }
        if (old == s.held.end()) break;
        s.bytes -= old->second.bytes;
        if (old->second.t.bmp) DeleteObject(old->second.t.bmp);
        s.held.erase(old);
    }
    if (wishes.empty()) { s.queue.erase(owner); s.shown.erase(owner); return out; }
    for (int n = (int)std::min<size_t>(q.size(), kWorkers); s.workers < n; ++s.workers) std::thread(Work).detach();
    return out;
}

void RetryThumbs() {
    State& s = St();
    std::lock_guard<std::mutex> l(s.lock);
    std::erase_if(s.held, [&](auto& x) {
        if (x.second.t.bmp) return false;
        s.bytes -= x.second.bytes;
        return true;
    });
}

size_t ThumbBytes() {
    std::lock_guard<std::mutex> l(St().lock);
    return St().bytes;
}

}  // namespace ui
