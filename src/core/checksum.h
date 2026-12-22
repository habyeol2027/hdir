#pragma once
#include <windows.h>

#include <atomic>
#include <string>
#include <utility>
#include <vector>

namespace core {

enum class HashKind { Sha256, Sha512, Sha1, Md5, Crc32 };
constexpr int kHashKinds = 5;
const wchar_t* HashName(HashKind k);          // "SHA-256"
const wchar_t* HashFileExt(HashKind k);       // ".sha256"
bool HashKindOf(size_t digits, HashKind& k);  // by the number of hexadecimal digits

// The checksum as lower-case digits. 0 or the Windows error; ERROR_CANCELLED. bytes grows as the file is read.
DWORD HashFile(const std::wstring& path, HashKind k, std::wstring& out, const std::atomic<bool>& cancel,
               std::atomic<unsigned long long>& bytes);

// Finds a checksum in what somebody copied from a web page or a list: "SHA256: AB12… *setup.exe". Empty: none.
std::wstring FindChecksum(const std::wstring& text, HashKind& k);

bool IsChecksumList(const std::wstring& path);  // "x.sha256", "SHA256SUMS", "x.sfv"
struct ListedFile {
    std::wstring name, path;  // as written, and in full; no path: one that is not followed, such as a network address
    std::wstring sum;
    HashKind kind;
};
// Reads the formats of sha256sum, of BSD and of SFV. Paths are relative to the list.
DWORD ReadChecksumList(const std::wstring& path, std::vector<ListedFile>& out);
// A list that sha256sum -c understands; an SFV for CRC-32. Replaces the file.
DWORD WriteChecksumList(const std::wstring& path, HashKind k, const std::vector<std::pair<std::wstring, std::wstring>>& pathAndSum);

// The files themselves and all that is in the folders. Links to folders are not followed.
struct FileToHash { std::wstring path; unsigned long long size; };
std::vector<FileToHash> FilesBelow(const std::vector<std::wstring>& paths, const std::atomic<bool>& cancel, int& unreadable);

}  // namespace core
