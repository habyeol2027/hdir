#pragma once
#include <memory>
#include <string>
#include <vector>

namespace core {

// Decrypts the data of one entry in a ZIP file. The bytes must come in order.
class ZipCipher {
public:
    virtual ~ZipCipher() = default;
    virtual void Decrypt(unsigned char* b, size_t n) = 0;
    virtual bool Genuine(const unsigned char* trailer) = 0;  // after all data; trailer: TrailerSize() bytes
    size_t HeaderSize() const { return header_; }            // in front of the data
    size_t TrailerSize() const { return trailer_; }          // behind it

protected:
    size_t header_ = 0, trailer_ = 0;
};

// The old PKWARE method. check: what the last byte of the header can be.
constexpr size_t kPkHeader = 12;
std::unique_ptr<ZipCipher> OpenPkCipher(const std::string& password, const unsigned char* header, unsigned char check, unsigned char check2);

// AES as in WinZip and 7-Zip. strength: 1, 2, 3 for 128, 192, 256 bits.
size_t AesHeader(int strength);
std::unique_ptr<ZipCipher> OpenAesCipher(const std::string& password, const unsigned char* header, int strength);

// Both return nullptr for a wrong password. They find most wrong ones, not all.

// A password as bytes. ZIP has no rule for letters beyond ASCII, so every usual encoding is to be tried.
std::vector<std::string> PasswordBytes(const std::wstring& password);

}  // namespace core
