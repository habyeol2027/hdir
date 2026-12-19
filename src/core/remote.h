#pragma once
#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/dir_listing.h"

namespace core {

// Files on servers: FTP, FTP with TLS, and SFTP. The paths are those of path_util.h: "sftp://user@host/folder".
// Nothing here runs, and no DLL for the network is loaded, before the first connection is made.

// code: 0 for success, an error of Windows, or one of these. text: for the user; empty: the text of Windows for code.
struct Status {
    DWORD code = 0;
    std::wstring text;
    explicit operator bool() const { return code != 0; }
};
enum : DWORD {  // bit 29: never an error of Windows
    ERR_REMOTE = 0x20000001,   // the server refused, see text
    ERR_REMOTE_LOGIN,          // a wrong user name or password
    ERR_REMOTE_TRUST,          // the server could not prove who it is, or the user did not accept it
    ERR_REMOTE_PROTOCOL,       // an answer that makes no sense
    ERR_REMOTE_MISSING         // the SSH client of Windows is not installed
};

struct RemoteEntry : Entry {
    int mode = -1;             // permissions of Unix, when known
    bool link = false;         // a symbolic link; isDir() tells of its target
    bool sized = true;         // size can be relied on
};

// One connection. From one thread at a time; every call blocks. Paths are like "/folder/file".
class RemoteFs {
public:
    using Sink = std::function<DWORD(const char*, size_t)>;               // 0 or an error, which ends the transfer
    using Source = std::function<DWORD(char*, size_t, size_t& got)>;      // got 0: the end
    virtual ~RemoteFs() = default;
    virtual Status Home(std::string& path) = 0;
    virtual Status List(const std::string& dir, std::vector<RemoteEntry>& out) = 0;  // without "." and ".."
    virtual Status Exists(const std::string& path, bool& yes) = 0;
    virtual Status Get(const std::string& path, const Sink& to) = 0;
    virtual Status Put(const std::string& path, const Source& from) = 0;             // makes sure that all of it arrived
    virtual Status MakeDir(const std::string& path) = 0;
    virtual Status RemoveFile(const std::string& path) = 0;
    virtual Status RemoveDir(const std::string& path) = 0;
    // replace: an existing file may go. Without it the server may still do so: ask Exists first.
    virtual Status Rename(const std::string& from, const std::string& to, bool replace) = 0;
    virtual void SetMeta(const std::string& path, const FILETIME* mtime, int mode) = 0;  // as far as the server can
    virtual Status Ping() = 0;
    virtual std::string Encode(const std::wstring& name) const;
    virtual std::wstring Decode(const std::string& name) const;

    const std::atomic<bool>* cancel = nullptr;  // looked at while waiting
    bool broken = false;                        // the connection can no longer be used
};

// What has to be asked while connecting. Comes from a worker thread, which waits for the answer.
struct RemoteAsk {
    enum Kind {
        Password,
        Prompt,       // anything else that an SSH server or a key wants to know; text: the question
        HostKey,      // the first connection to an SSH server
        Certificate,  // not valid; text: why
        Plain         // without any encryption
    } kind;
    std::wstring base;
    std::wstring text;
    std::wstring print;    // HostKey, Certificate: the fingerprint
    bool wrong = false;    // Password: the last one was
    std::wstring answer;   // out
    bool ok = false;       // out
};
void SetRemoteAsker(std::function<void(RemoteAsk&)> ask);

// What is known of a server. Those that are not set here work as well, with nothing but their address.
struct RemoteServer {
    std::wstring name, url;      // url: with the folder to open
    std::wstring keyFile;        // SFTP
    std::wstring certificate;    // FTPS: the SHA-256 of one the user has accepted although it is not valid
    bool plainOk = false;        // FTP: the user knows that nothing is encrypted
    bool oldNames = false;       // FTP: the names are in the encoding of the country, not in UTF-8. Found out by itself
};
void SetRemoteServer(const RemoteServer& s);
RemoteServer GetRemoteServer(const std::wstring& base);
// Passwords are kept in memory until the program ends or RemoteDisconnect, and on disk only with save,
// in the Credential Manager of Windows, once the server has accepted them. An empty one: it will be asked for.
void SetRemotePassword(const std::wstring& base, const std::wstring& password, bool save);
bool HasSavedPassword(const std::wstring& base);
void DeleteSavedPassword(const std::wstring& base);    // also one that would be saved once accepted
void RemoteDisconnect(const std::wstring& base);       // closes what is idle and forgets the password
void SetKnownHostsFile(const std::wstring& file);      // where accepted keys of SSH servers go
void DeleteKnownHosts();                               // that file, not the one of Windows itself

// Finds an idle connection or makes a new one, and gives it back at the end.
class RemoteLease {
public:
    RemoteLease(const std::wstring& base, const std::atomic<bool>* cancel) : base_(base), cancel_(cancel) {}
    ~RemoteLease();
    RemoteLease(const RemoteLease&) = delete;
    RemoteLease& operator=(const RemoteLease&) = delete;
    Status Open();                 // also again, after the connection broke
    RemoteFs& fs() { return *fs_; }

private:
    bool Reuse();
    std::wstring base_;
    const std::atomic<bool>* cancel_;
    unsigned epoch_ = 0;
    std::unique_ptr<RemoteFs> fs_;
};

// Reads one folder. real: its path, when the one after the login was asked for.
ListResult ListRemote(const std::wstring& path, ListOptions opt, const std::atomic<bool>* cancel, std::wstring& real);

// When the program was started by ssh.exe to ask for a password: answers and returns true.
bool AnswerSsh(int& exitCode);

// ---- For the modules and the tests ----

struct RemoteAddress { std::wstring scheme, user, host; int port = 0; };
bool ParseRemote(const std::wstring& path, RemoteAddress& a);  // false: cannot be used

// Both ask for what they need and store in the session what was accepted.
std::unique_ptr<RemoteFs> ConnectFtp(const std::wstring& base, const std::atomic<bool>* cancel, Status& st);
std::unique_ptr<RemoteFs> ConnectSftp(const std::wstring& base, const std::atomic<bool>* cancel, Status& st);

bool AskRemote(RemoteAsk& a);  // returns a.ok
// The password to try: the known one, or what the user types. wrong: the last one was refused.
bool PasswordFor(const std::wstring& base, bool wrong, std::wstring& password);
void PasswordWorked(const std::wstring& base);

std::string ToUtf8(const std::wstring& s);
std::wstring FromUtf8(const std::string& s, bool* valid = nullptr);
FILETIME FromUnix(long long seconds);
// Names that would lead elsewhere or break the protocol: "", ".", "..", with a slash, a line break or a zero.
bool BadRemoteName(const std::string& name);
Status Refused(const std::wstring& said);
std::wstring KnownHostsFile();

}  // namespace core
