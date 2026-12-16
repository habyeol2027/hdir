#include "core/zip_crypto.h"

#include <windows.h>
#include <bcrypt.h>
#include <zlib.h>

#include <algorithm>
#include <cstring>

namespace core {
namespace {

class PkCipher : public ZipCipher {
public:
    explicit PkCipher(const std::string& password) : table_(get_crc_table()) {
        header_ = kPkHeader;
        for (char c : password) Update((unsigned char)c);
    }
    void Decrypt(unsigned char* b, size_t n) override {
        for (size_t i = 0; i < n; ++i) {
            unsigned t = (k2_ | 2) & 0xFFFF;
            b[i] ^= (unsigned char)(t * (t ^ 1) >> 8);
            Update(b[i]);
        }
    }
    bool Genuine(const unsigned char*) override { return true; }  // only the CRC of the file tells

private:
    void Update(unsigned char c) {
        k0_ = Crc(k0_, c);
        k1_ = (k1_ + (k0_ & 0xFF)) * 134775813u + 1;
        k2_ = Crc(k2_, (unsigned char)(k1_ >> 24));
    }
    unsigned Crc(unsigned k, unsigned char c) const { return (unsigned)table_[(k ^ c) & 0xFF] ^ k >> 8; }

    const z_crc_t* table_;
    unsigned k0_ = 0x12345678, k1_ = 0x23456789, k2_ = 0x34567890;
};

struct Algorithms {
    BCRYPT_ALG_HANDLE aes = nullptr, hmac = nullptr;
    bool ok;
    Algorithms() {
        ok = BCryptOpenAlgorithmProvider(&aes, BCRYPT_AES_ALGORITHM, nullptr, 0) >= 0 &&
             BCryptSetProperty(aes, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB, sizeof BCRYPT_CHAIN_MODE_ECB, 0) >= 0 &&
             BCryptOpenAlgorithmProvider(&hmac, BCRYPT_SHA1_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) >= 0;
    }
};
const Algorithms& Alg() {
    static const Algorithms a;
    return a;
}

constexpr size_t kAesTrailer = 10, kBlock = 16;

class AesCipher : public ZipCipher {
public:
    AesCipher(size_t header) {
        header_ = header;
        trailer_ = kAesTrailer;
    }
    ~AesCipher() override {
        if (key_) BCryptDestroyKey(key_);
        if (hash_) BCryptDestroyHash(hash_);
    }
    bool Init(unsigned char* keys, size_t n) {  // the key for the data, then the one for the signature
        return BCryptGenerateSymmetricKey(Alg().aes, &key_, nullptr, 0, keys, (ULONG)n, 0) >= 0 &&
               BCryptCreateHash(Alg().hmac, &hash_, nullptr, 0, keys + n, (ULONG)n, 0) >= 0;
    }
    void Decrypt(unsigned char* b, size_t n) override {
        if (BCryptHashData(hash_, b, (ULONG)n, 0) < 0) failed_ = true;
        while (n) {
            if (used_ == sizeof stream_) Refill();
            size_t k = std::min(n, sizeof stream_ - used_);
            for (size_t i = 0; i < k; ++i) b[i] ^= stream_[used_ + i];
            used_ += k;
            b += k;
            n -= k;
        }
    }
    bool Genuine(const unsigned char* trailer) override {
        unsigned char mac[20];
        return BCryptFinishHash(hash_, mac, sizeof mac, 0) >= 0 && !failed_ && !memcmp(mac, trailer, kAesTrailer);
    }

private:
    void Refill() {  // counter mode, the counter being little-endian and starting at 1
        memset(stream_, 0, sizeof stream_);
        for (size_t i = 0; i < sizeof stream_; i += kBlock) {
            ++count_;
            memcpy(stream_ + i, &count_, sizeof count_);
        }
        ULONG got = 0;
        if (BCryptEncrypt(key_, stream_, sizeof stream_, nullptr, nullptr, 0, stream_, sizeof stream_, &got, 0) < 0) failed_ = true;
        used_ = 0;
    }

    BCRYPT_KEY_HANDLE key_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    unsigned char stream_[4096];
    size_t used_ = sizeof stream_;
    unsigned long long count_ = 0;
    bool failed_ = false;
};

}  // namespace

std::unique_ptr<ZipCipher> OpenPkCipher(const std::string& password, const unsigned char* header, unsigned char check, unsigned char check2) {
    auto c = std::make_unique<PkCipher>(password);
    unsigned char h[kPkHeader];
    memcpy(h, header, sizeof h);
    c->Decrypt(h, sizeof h);
    if (h[kPkHeader - 1] != check && h[kPkHeader - 1] != check2) return nullptr;
    return c;
}

size_t AesHeader(int strength) { return 4 + 4 * (size_t)strength + 2; }  // the salt and two bytes to check the password

std::unique_ptr<ZipCipher> OpenAesCipher(const std::string& password, const unsigned char* header, int strength) {
    size_t salt = 4 + 4 * (size_t)strength, key = 8 + 8 * (size_t)strength;
    unsigned char keys[2 * 32 + 2];
    if (!Alg().ok || BCryptDeriveKeyPBKDF2(Alg().hmac, (PUCHAR)password.data(), (ULONG)password.size(), (PUCHAR)header, (ULONG)salt, 1000,
                                           keys, (ULONG)(2 * key + 2), 0) < 0)
        return nullptr;
    auto c = std::make_unique<AesCipher>(AesHeader(strength));
    bool ok = !memcmp(keys + 2 * key, header + salt, 2) && c->Init(keys, key);
    SecureZeroMemory(keys, sizeof keys);
    if (!ok) return nullptr;
    return c;
}

std::vector<std::string> PasswordBytes(const std::wstring& w) {
    std::vector<std::string> v;
    for (UINT cp : {(UINT)CP_UTF8, (UINT)CP_ACP, (UINT)CP_OEMCP}) {
        std::string s(WideCharToMultiByte(cp, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), '\0');
        WideCharToMultiByte(cp, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
        if (std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
    }
    return v;
}

}  // namespace core
