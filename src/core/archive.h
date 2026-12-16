#pragma once
#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>

namespace core {

// Reads 7z, RAR and TAR files, the latter also compressed, with the libarchive that is a part of Windows
// (archiveint.dll). It is loaded on first use. Older versions of Windows know fewer formats, or have none.

// The length of the extension: 3 for "a.7z", 7 for "a.tar.gz", 0 for a file that is not such an archive.
size_t ForeignExt(const std::wstring& name);

struct ArchiveItem {
    std::wstring name;  // as it is in the archive: not safe to use as a path
    unsigned long long size = 0;
    bool sized = true;  // the archive tells the size
    bool dir = false, link = false, encrypted = false;
    FILETIME mtime{};
};

// Goes through an archive from its beginning to its end; there is no other way to read many of them.
class ArchiveReader {
public:
    ArchiveReader();
    ~ArchiveReader();
    ArchiveReader(const ArchiveReader&) = delete;
    ArchiveReader& operator=(const ArchiveReader&) = delete;

    // cancel must outlive the reader. Errors: ERROR_NOT_SUPPORTED: not with this version of Windows;
    // ERROR_FILE_ENCRYPTED: even the names are encrypted; ERROR_FILE_CORRUPT; ERROR_CANCELLED.
    DWORD Open(const std::wstring& path, const std::atomic<bool>* cancel);
    DWORD Next(ArchiveItem& item);  // ERROR_NO_MORE_FILES at the end

    // The content of an item; index counts the calls of Next from 0. Goes on from the last one, or starts over
    // for an earlier one. Also ERROR_INVALID_FUNCTION: a kind of compression that is not supported.
    DWORD Read(unsigned long long index, const std::function<DWORD(const unsigned char*, size_t)>& sink);

private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace core
