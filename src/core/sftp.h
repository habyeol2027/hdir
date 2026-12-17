#pragma once
#include <memory>
#include <string>

#include "core/remote.h"

namespace core {

struct Patience {
    const std::atomic<bool>* cancel = nullptr;
    int timeout = 30000;  // ms
    int grace = 0;        // ms after a cancel: breaking off in the middle would cost the connection
};

// The way to an SFTP server: ssh.exe, or whatever the tests put in its place.
class SftpLink {
public:
    virtual ~SftpLink() = default;
    virtual Status Read(char* to, size_t size, size_t& got, const Patience& p) = 0;  // got 0: ended
    virtual Status Write(const char* from, size_t size, const Patience& p) = 0;
};

// Never null; st tells whether it can be used.
std::unique_ptr<RemoteFs> StartSftp(std::unique_ptr<SftpLink> link, const std::atomic<bool>* cancel, int timeout, Status& st);
// Runs a program and talks with it over its input and output.
std::unique_ptr<SftpLink> RunSftp(const std::wstring& commandLine, Status& st);

}  // namespace core
