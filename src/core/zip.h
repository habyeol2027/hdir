#pragma once
#include <memory>
#include <string>
#include <vector>

#include "core/dir_listing.h"
#include "core/file_ops.h"

namespace core {

struct ZipEntry {
    std::wstring path;  // "folder\\file.txt"; always relative and valid on Windows
    bool dir = false;
    unsigned long long size = 0, packed = 0, offset = 0;
    unsigned crc = 0;
    unsigned short method = 0, flags = 0;
    unsigned char aes = 0;    // 1, 2, 3: AES with 128, 192, 256 bits
    bool noCrc = false;       // crc is not set; the AES signature does its work
    unsigned dosTime = 0;
    FILETIME mtime{};
    bool encrypted() const { return flags & 1; }
};

// The table of contents. The file itself is not kept open.
struct ZipFile {
    std::wstring path;
    std::vector<ZipEntry> entries;
    unsigned long long shift = 0;  // data in front of the archive, as in self-extracting files
    std::string zone;              // the "downloaded from the Internet" mark, passed on to extracted files
};

// "C:\a.zip\sub" -> "C:\a.zip" and "sub". false when no part of the path is a ZIP file.
bool SplitArchive(const std::wstring& path, std::wstring& zip, std::wstring& inner);
bool IsZipName(const std::wstring& name);

std::shared_ptr<const ZipFile> OpenZip(const std::wstring& path, DWORD* err);  // cached until the file changes
// One file as a whole. 0 or the error; limit guards against archives that blow up.
DWORD ReadZipFile(const std::wstring& zip, const std::wstring& inner, unsigned long long limit, std::string& out);
ListResult ListZip(const ZipFile& z, const std::wstring& inner, ListOptions opt);

// Passwords that worked are kept in memory, never on disk, and tried first on the next encrypted file.
// items: paths inside the archive, files or folders; "" stands for all of it. They arrive in dest under their own names.
OpResult ExtractItems(const std::wstring& zip, const std::vector<std::wstring>& items, const std::wstring& dest, Hooks& h, Progress& p);
OpResult PackItems(const std::vector<std::wstring>& src, const std::wstring& zip, Hooks& h, Progress& p);

// Both change an existing archive. The new one is completed next to it and then takes its place, so that
// after an error or a cancel the old one is still there, untouched. What stays is copied as it is, compressed
// or encrypted in any way. Neither can be undone.
OpResult AddToZip(const std::vector<std::wstring>& src, const std::wstring& zip, const std::wstring& inner, Hooks& h, Progress& p);
OpResult RemoveFromZip(const std::wstring& zip, const std::vector<std::wstring>& items, Hooks& h, Progress& p);

}  // namespace core
