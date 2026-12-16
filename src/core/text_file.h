#pragma once
#include <windows.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace core {

enum class Encoding { Utf8, Utf16LE, Utf16BE, Cp949 };

struct TextLine {
    unsigned long long start = 0;
    unsigned long long next = 0;      // start of the following line
    std::wstring text;                // without the line break
    std::vector<unsigned> at;         // byte offset from start for every character, plus the end
};

// Reads text at any byte offset without loading or indexing the file, so that a file of many
// gigabytes opens as fast as a small one.
class TextFile {
public:
    static constexpr unsigned kMaxLine = 16384;  // bytes; longer lines are shown in pieces

    TextFile() = default;
    ~TextFile() { Close(); }
    TextFile(const TextFile&) = delete;
    TextFile& operator=(const TextFile&) = delete;

    DWORD Open(const std::wstring& path);  // 0 or the Windows error; detects the encoding
    void OpenMemory(std::shared_ptr<const std::string> utf8);  // text taken out of a document
    const std::shared_ptr<const std::string>& memory() const { return mem_; }
    void Close();
    unsigned long long size() const { return size_; }
    unsigned long long begin() const { return enc == detected_ ? bom_ : 0; }
    bool binary() const { return binary_; }

    Encoding enc = Encoding::Utf8;

    size_t Read(unsigned long long off, void* buf, size_t n);
    TextLine Line(unsigned long long off);
    unsigned long long LineStart(unsigned long long off);  // of the line that contains off
    unsigned long long PrevLine(unsigned long long start);
    std::wstring Decode(unsigned long long from, unsigned long long to);
    std::string Encode(const std::wstring& s) const;

    // Offset of the next match at or after `from`, ignoring ASCII case, or npos.
    static constexpr unsigned long long npos = ~0ull;
    unsigned long long Find(const std::string& bytes, unsigned long long from, const std::atomic<bool>& cancel);

private:
    int unit() const { return enc == Encoding::Utf16LE || enc == Encoding::Utf16BE ? 2 : 1; }
    unsigned Unit(const unsigned char* p) const;
    // Decodes one character at p. Returns its length in bytes, 0 when it is cut off at the end.
    int DecodeOne(const unsigned char* p, size_t n, bool last, wchar_t out[2], int& outLen) const;
    void Detect();

    std::shared_ptr<const std::string> mem_;
    HANDLE h_ = INVALID_HANDLE_VALUE;
    unsigned long long size_ = 0;
    unsigned bom_ = 0;
    Encoding detected_ = Encoding::Utf8;
    bool binary_ = false;
    std::vector<unsigned char> cache_;
    unsigned long long cacheAt_ = 0;
};

}  // namespace core
