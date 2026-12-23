#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/file_index.h"

namespace core {

struct PcDrive {
    std::wstring root;  // "C:\"
    DWORD serial = 0;
    bool network = false;
    bool watch = false;  // changes are followed. Not on USB drives: Windows could not eject them while a folder is held open
};
std::vector<PcDrive> PcDrives(bool network);  // those with a disk in them; network: with the connected network drives

enum class PcSort { Name, Folder, Size, Date };
struct PcQuery {
    std::wstring name;   // as in NameFilter
    FileKind kind = FileKind::All;
    std::wstring drive;  // "C:\"; empty: all
    PcSort sort = PcSort::Name;
    bool desc = false;
    bool empty() const { return NameFilter(name).empty() && kind == FileKind::All; }  // nothing is searched for
};
struct PcResult {
    struct Hit { uint32_t drive, id; };
    std::vector<std::shared_ptr<FileIndex>> drives;
    std::vector<Hit> hits;        // up to kPcMax
    unsigned long long total = 0;
    unsigned run = 0;             // the number of the question
    Entry Get(size_t i) const { return drives[hits[i].drive]->Get(hits[i].id); }
    std::wstring Dir(size_t i) const { return drives[hits[i].drive]->Dir(hits[i].id); }
    std::wstring Path(size_t i) const { return drives[hits[i].drive]->Path(hits[i].id); }
};
constexpr size_t kPcMax = 100000;

struct PcState {
    enum Phase { Ready, Reading, Checking } phase = Ready;  // Reading: a drive for the first time; Checking: reading it again behind the old list
    unsigned long long items = 0;  // known so far
    std::wstring dir;              // being read
    size_t memory = 0;
};

// The names of all files of the computer: made when they are wanted for the first time, kept in files, and followed while the
// program runs. Its threads start with the first Open.
class PcIndex {
public:
    // folder: where the files are kept. drives: for the tests, instead of PcDrives.
    explicit PcIndex(std::wstring folder, std::function<std::vector<PcDrive>(bool)> drives = PcDrives);
    ~PcIndex();  // waits for its threads
    PcIndex(const PcIndex&) = delete;

    // told is called from other threads: there is another result (true), or the state or an item changed.
    void Open(bool network, std::function<void(bool result)> told);
    void Close();  // the lists leave the memory once they are saved; one that is being made is finished first

    unsigned Ask(const PcQuery& q);             // replaces the question before; returns its number
    std::shared_ptr<const PcResult> Result();   // the latest one; never null
    PcState State();
    void Again();                               // reads all drives again
    void Changed(const std::vector<std::wstring>& folders);  // for what the program did itself
    void Freshen(std::shared_ptr<const PcResult> r, std::vector<uint32_t> rows);  // takes sizes and dates of these rows from the disk

    unsigned long long Stored() const;          // the size of the files
    bool Clear();                               // deletes them. Only while it is closed

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}  // namespace core
