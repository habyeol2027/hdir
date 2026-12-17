#pragma once
#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>

#include "core/remote.h"

namespace core {

// A certificate that was not valid: the reason, its SHA-256 as hex, and its raw bytes. true: go on.
using CertificateAsk = std::function<bool(const std::wstring& why, const std::wstring& sha256)>;

// Shared by the connections to one server, which lets Windows resume the TLS session on the second one.
class TlsClient {
public:
    ~TlsClient();
    Status Open();
    std::wstring host;
    std::string certificate;  // of the first connection; the others must show the same one
    CertificateAsk ask;

private:
    friend class NetStream;
    void* cred_ = nullptr;
};

// A TCP connection, optionally with TLS. Waits in short steps, to notice a cancel.
class NetStream {
public:
    NetStream();
    ~NetStream();
    NetStream(const NetStream&) = delete;
    NetStream& operator=(const NetStream&) = delete;

    const std::atomic<bool>* cancel = nullptr;
    int timeout = 30000;  // ms without any progress

    Status Connect(const std::wstring& host, int port);
    Status ConnectSame(const NetStream& other, int port);  // to the same computer
    Status StartTls(TlsClient& t);
    Status Read(char* to, size_t size, size_t& got);       // got 0: the other side closed
    Status Write(const char* from, size_t size);
    bool Pending() const;   // something arrived that was not read yet
    void Finish();          // no more writes
    void Close();
    bool v6() const;

private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace core
