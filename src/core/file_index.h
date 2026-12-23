#pragma once
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

#include "core/dir_listing.h"
#include "core/filter.h"

namespace core {

enum class FileKind { All, Folders, Documents, Pictures, Videos };

struct IndexProgress {
    std::atomic<bool> cancel{false};
    std::atomic<unsigned long long> items{0};
    std::mutex m;
    std::wstring dir;  // guarded by m
};

// The names of all files and folders of one drive, or of one folder in the tests, in little memory: about 25 bytes and
// the name in UTF-8 for each. An item is known by its number, which stays the same as long as the object lives.
// All functions can be called from several threads.
class FileIndex {
public:
    explicit FileIndex(std::wstring root);
    const std::wstring& root() const { return root_; }

    // Reads all folders. Blocking. Items can be found from the first moment on. false: cancelled, or the root is unreadable.
    // Folder links are not followed, and what is in the recycle bin is left out.
    bool Build(IndexProgress& p, int threads);

    // Reads these folders again, and all of those that are new in them. changed: the items that came or went.
    void Refresh(const std::vector<std::wstring>& folders, const std::atomic<bool>& cancel, std::vector<uint32_t>& changed);

    // Appends the numbers of what matches, up to max; total counts all of them.
    void Find(const NameFilter& name, FileKind kind, const std::atomic<bool>& cancel, size_t max, std::vector<uint32_t>& out, unsigned long long& total) const;
    bool Matches(uint32_t id, const NameFilter& name, FileKind kind) const;  // whether it is there or gone

    Entry Get(uint32_t id) const;  // without the sort key
    // For sorting very many: of all of these at once.
    enum class Number { Size, Date, Created, Folder };  // Size: 0 for folders, else one more than it is; Folder: as Folder()
    void Numbers(Number what, const uint32_t* ids, size_t n, unsigned long long* out) const;
    void Names(const uint32_t* ids, size_t n, const std::function<void(size_t, const std::wstring&)>& take) const;
    uint32_t Folder(uint32_t id) const;
    std::wstring Path(uint32_t id) const;
    std::wstring Dir(uint32_t id) const;  // the folder it is in
    bool Alive(uint32_t id) const;
    // Takes the size and the dates from the disk. gone: there is no such file any more. true: something was different.
    bool Freshen(uint32_t id, bool& gone);

    size_t Count() const;   // of what is there
    size_t Memory() const;  // in bytes

    // The file is replaced only once it is fully written. stamp tells whether it is still the same one later.
    bool Save(const std::wstring& file, unsigned long long stamp) const;
    // Null for a file that is missing, damaged or of another version.
    static std::shared_ptr<FileIndex> Load(const std::wstring& file, const std::wstring& root, unsigned long long& stamp);

private:
    struct Listing;
    static DWORD List(const std::wstring& dir, bool top, Listing& out, const std::atomic<bool>& cancel);
    bool Scan(std::vector<std::pair<uint32_t, std::wstring>> todo, IndexProgress* p, const std::atomic<bool>& cancel, int threads, std::vector<uint32_t>* added);
    uint32_t Append(uint32_t folder, const Listing& l, size_t row);  // with the lock held
    void Room(size_t items, size_t bytes);
    void Rehash();
    void Enter(uint32_t id);
    uint32_t Resolve(const std::wstring& folder) const;  // kNone when it is not there
    std::wstring PathNow(uint32_t id) const;
    bool Fits(uint32_t id, const NameFilter& name, FileKind kind, std::wstring& buffer) const;

    static constexpr uint32_t kNone = ~0u;
    enum : uint8_t { kDir = 1, kHidden = 2, kSystem = 4, kLink = 8, kReadOnly = 16, kDead = 128 };

    const std::wstring root_;
    mutable std::shared_mutex m_;
    // Item 0 is the root. A folder always comes before what is in it.
    std::vector<uint32_t> name_, parent_, time_, created_, sizeLow_;  // name_: where it begins in names_; the times: seconds since 1980
    std::vector<uint16_t> sizeHigh_;
    std::vector<uint8_t> flags_;
    std::vector<char> names_;  // each ends with a zero
    size_t alive_ = 0;
    std::vector<uint32_t> slots_;  // a hash table of the folders; empty until the first Refresh
    size_t folders_ = 0;
};

}  // namespace core
