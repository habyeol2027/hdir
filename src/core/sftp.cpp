// SFTP version 3 over the SSH client of Windows. ssh.exe makes the connection, checks the key of the server and logs in;
// for what it has to ask, it starts this program once more, which hands the question over through a pipe (see AnswerSsh).
#include "core/sftp.h"

#include <bcrypt.h>
#include <sddl.h>
#include <shellapi.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

#include "core/i18n.h"
#include "core/path_util.h"

namespace core {

std::function<std::unique_ptr<SftpLink>()> testSftpLink;  // for the tests: a server without a network

namespace {

using ull = unsigned long long;
constexpr const wchar_t* kPipeVar = L"HDIR_ASK_PIPE";

Status Lost() { return {ERROR_NETNAME_DELETED, Tr(L"The connection to the server was lost.")}; }
Status Silent() { return {ERROR_SEM_TIMEOUT, Tr(L"The server does not respond.")}; }
Status Nonsense() { return {ERR_REMOTE_PROTOCOL, Tr(L"The server sent an answer that makes no sense.")}; }

// ---- Pipes ----

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x == INVALID_HANDLE_VALUE ? nullptr : x) {}
    ~Handle() { Close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    void Close() { if (h) CloseHandle(h); h = nullptr; }
    void Take(HANDLE x) { Close(); h = x == INVALID_HANDLE_VALUE ? nullptr : x; }
};

std::wstring PipeName() {
    unsigned char r[16]{};
    BCryptGenRandom(nullptr, r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    std::wstring s = L"\\\\.\\pipe\\hdir-";
    for (unsigned char c : r) { s += L"0123456789abcdef"[c >> 4]; s += L"0123456789abcdef"[c & 15]; }
    return s;
}

// The end of a pipe that can be waited for. Only this user can open the other one.
HANDLE MakePipe(const std::wstring& name, DWORD access) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, FALSE};
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)(A;;GA;;;SY)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr);
    if (!sa.lpSecurityDescriptor) return INVALID_HANDLE_VALUE;
    HANDLE h = CreateNamedPipeW(name.c_str(), access | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                1 << 18, 1 << 18, 0, &sa);
    DWORD e = GetLastError();
    LocalFree(sa.lpSecurityDescriptor);
    SetLastError(e);
    return h;
}

// One operation on a pipe. begin starts it; alive is called about ten times a second, and false ends the waiting.
template <class B, class F>
bool Run(HANDLE h, DWORD& n, B begin, F alive) {
    Handle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    OVERLAPPED o{};
    o.hEvent = ev.h;
    n = 0;
    if (!begin(&o)) {
        DWORD e = GetLastError();
        if (e == ERROR_PIPE_CONNECTED) return true;
        if (e != ERROR_IO_PENDING) return false;
    }
    while (WaitForSingleObject(ev.h, 100) == WAIT_TIMEOUT)
        if (!alive()) {
            CancelIoEx(h, &o);
            if (GetOverlappedResult(h, &o, &n, TRUE)) return true;  // it was done just then
            SetLastError(ERROR_OPERATION_ABORTED);
            return false;
        }
    return GetOverlappedResult(h, &o, &n, TRUE) != 0;
}

// What ssh.exe says about a failure, in words for the user. It always speaks English.
Status Explain(std::string said) {
    auto has = [&](const char* s) { return said.find(s) != std::string::npos; };
    if (has("IDENTIFICATION HAS CHANGED"))
        return {ERR_REMOTE_TRUST, Tr(L"The key of this server has changed, so it may be another computer. No password was sent.") + (L"\n" +
                Tr(L"If you know that the server was set up anew, remove its old key from {0}", KnownHostsFile()))};
    if (has("Host key verification failed")) return {ERR_REMOTE_TRUST, Tr(L"The key of the server was not accepted.")};
    if (has("Permission denied") || has("Too many authentication failures")) return {ERR_REMOTE_LOGIN, Tr(L"The user name, the password or the key is wrong.")};
    if (has("Could not resolve hostname")) return {ERROR_HOST_UNREACHABLE, Tr(L"The server was not found.")};
    if (has("Connection refused")) return {ERROR_CONNECTION_REFUSED, Tr(L"The server refused the connection. Check the address and the port.")};
    if (has("timed out")) return Silent();
    if (has("subsystem request failed")) return {ERR_REMOTE, Tr(L"This SSH server does not offer SFTP.")};
    while (!said.empty() && isspace((unsigned char)said.back())) said.pop_back();
    std::string last = said.substr(said.find_last_of("\r\n") + 1);
    return last.empty() ? Lost() : Status{ERR_REMOTE, L"ssh: " + FromUtf8(last.substr(0, 300))};
}

class ProcessLink : public SftpLink {
public:
    ~ProcessLink() override {
        stop_ = true;
        in_.Close();
        out_.Close();
        if (job_.h) TerminateJobObject(job_.h, 1);
        if (err_.joinable()) err_.join();
        if (asks_.joinable()) asks_.join();
    }

    // base: the server that questions are about; empty: there will be none.
    Status Start(std::wstring cmd, const std::wstring& base) {
        base_ = base;
        std::wstring in = PipeName(), out = PipeName(), ask = PipeName();
        in_.Take(MakePipe(in, PIPE_ACCESS_OUTBOUND));
        out_.Take(MakePipe(out, PIPE_ACCESS_INBOUND));
        if (!in_.h || !out_.h) return {GetLastError(), L""};
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        Handle childIn(CreateFileW(in.c_str(), GENERIC_READ, 0, &sa, OPEN_EXISTING, 0, nullptr));
        Handle childOut(CreateFileW(out.c_str(), GENERIC_WRITE, 0, &sa, OPEN_EXISTING, 0, nullptr));
        Handle errRead, childErr;
        if (!childIn.h || !childOut.h || !CreatePipe(&errRead.h, &childErr.h, nullptr, 0)) return {GetLastError(), L""};
        SetHandleInformation(childErr.h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);

        std::wstring env;
        LPWCH all = GetEnvironmentStringsW();
        for (LPWCH p = all; *p; p += wcslen(p) + 1)
            if (_wcsnicmp(p, L"SSH_ASKPASS", 11)) env.append(p, wcslen(p) + 1);
        FreeEnvironmentStringsW(all);
        if (!base.empty()) {
            ask_.Take(MakePipe(ask, PIPE_ACCESS_DUPLEX));
            if (!ask_.h) return {GetLastError(), L""};
            std::wstring exe(32768, L'\0');
            exe.resize(GetModuleFileNameW(nullptr, exe.data(), (DWORD)exe.size()));
            for (auto& v : {L"SSH_ASKPASS=" + exe, std::wstring(L"SSH_ASKPASS_REQUIRE=force"), kPipeVar + (L"=" + ask)}) env.append(v.c_str(), v.size() + 1);
        }
        env += L'\0';

        // Only these three handles go to the new process, whatever else is open at the moment.
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof si;
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = childIn.h;
        si.StartupInfo.hStdOutput = childOut.h;
        si.StartupInfo.hStdError = childErr.h;
        HANDLE pass[] = {childIn.h, childOut.h, childErr.h};
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<char> list(size);
        si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)list.data();
        InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof pass, nullptr, nullptr);
        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, env.data(), nullptr, &si.StartupInfo, &pi);
        DWORD err = GetLastError();
        DeleteProcThreadAttributeList(si.lpAttributeList);
        if (!ok) return {err, L""};
        Handle process(pi.hProcess), thread(pi.hThread);
        job_.Take(CreateJobObjectW(nullptr, nullptr));  // the process, and those it starts, end with HDir
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job_.h, JobObjectExtendedLimitInformation, &li, sizeof li);
        if (!AssignProcessToJobObject(job_.h, process.h)) {
            err = GetLastError();
            TerminateProcess(process.h, 1);
            return {err, L""};
        }
        err_ = std::thread([this, h = errRead.h] {
            char b[1024];
            DWORD n = 0;
            while (ReadFile(h, b, sizeof b, &n, nullptr) && n) {
                std::lock_guard<std::mutex> l(lock_);
                said_.append(b, n);
                if (said_.size() > 16384) said_.erase(0, said_.size() - 8192);
            }
            CloseHandle(h);
            ended_ = true;
        });
        errRead.h = nullptr;
        if (ask_.h) asks_ = std::thread([this] { Answer(); });
        ResumeThread(thread.h);
        return {};
    }

    Status Read(char* to, size_t size, size_t& got, const Patience& p) override { return Move(out_.h, to, nullptr, size, got, p); }
    Status Write(const char* from, size_t size, const Patience& p) override {
        for (size_t n = 0; size; from += n, size -= n)
            if (Status st = Move(in_.h, nullptr, from, size, n, p)) return st;
        return {};
    }

    Status Why() {  // after the process has ended
        for (int i = 0; i < 100 && !ended_; ++i) Sleep(10);  // its last words may still be on the way
        std::lock_guard<std::mutex> l(lock_);
        return refused_ ? Status{ERROR_CANCELLED, L""} : Explain(said_);
    }
    bool usedPassword() const { return usedPassword_; }
    bool wrong = false;  // set before Start: the password of the connection before was refused

private:
    Status Move(HANDLE h, char* to, const char* from, size_t size, size_t& got, const Patience& p) {
        DWORD n = 0, len = (DWORD)std::min<size_t>(size, 1 << 18);
        ULONGLONG until = GetTickCount64() + (ULONGLONG)p.timeout, stop = 0;
        Status why = Lost();
        bool ok = Run(h, n, [&](OVERLAPPED* o) { return to ? ReadFile(h, to, len, nullptr, o) : WriteFile(h, from, len, nullptr, o); }, [&] {
            ULONGLONG now = GetTickCount64();
            if (p.cancel && *p.cancel) {
                if (!stop) stop = now + (ULONGLONG)p.grace;
                if (now >= stop) { why = {ERROR_CANCELLED, L""}; return false; }
            }
            if (asking_) until = now + (ULONGLONG)p.timeout;  // the user takes as long as it takes
            if (now > until) { why = Silent(); return false; }
            return true;
        });
        got = n;
        if (ok) return n || to ? Status{} : Lost();
        if (to && GetLastError() == ERROR_BROKEN_PIPE) return {};  // got 0: the end
        return why;
    }

    // Serves the questions of ssh.exe, one after the other.
    void Answer() {
        auto alive = [this] { return !stop_; };
        DWORD n = 0;
        while (!stop_) {
            if (!Run(ask_.h, n, [&](OVERLAPPED* o) { return ConnectNamedPipe(ask_.h, o); }, alive)) return;
            std::string q;
            char b[4096];
            while (q.find('\0') == std::string::npos && q.size() < 65536 &&
                   Run(ask_.h, n, [&](OVERLAPPED* o) { return ReadFile(ask_.h, b, sizeof b, nullptr, o); }, alive) && n)
                q.append(b, n);
            if (size_t z = q.find('\0'); z != std::string::npos) {
                std::wstring a;
                bool ok = Decide(FromUtf8(q.substr(0, z)), a);
                std::string r = (ok ? "+" : "-") + ToUtf8(a) + '\0';
                Run(ask_.h, n, [&](OVERLAPPED* o) { return WriteFile(ask_.h, r.data(), (DWORD)r.size(), nullptr, o); }, alive);
                // The other side ends the connection once it has read the answer.
                Run(ask_.h, n, [&](OVERLAPPED* o) { return ReadFile(ask_.h, b, 1, nullptr, o); }, alive);
                SecureZeroMemory(r.data(), r.size());
                if (!a.empty()) SecureZeroMemory(a.data(), a.size() * sizeof(wchar_t));
            }
            DisconnectNamedPipe(ask_.h);
        }
    }

    bool Decide(const std::wstring& prompt, std::wstring& answer) {
        asking_ = true;
        std::wstring low = prompt;
        for (auto& c : low) c = (wchar_t)towlower(c);
        auto has = [&](const wchar_t* s) { return low.find(s) != std::wstring::npos; };
        RemoteAsk a{RemoteAsk::Prompt, base_, prompt, L"", false, L"", false};
        bool ok;
        if (has(L"(yes/no")) {
            a.kind = RemoteAsk::HostKey;
            if (size_t i = prompt.find(L"SHA256:"); i != std::wstring::npos) a.print = prompt.substr(i, prompt.find_first_of(L" \r\n", i) - i);
            while (!a.print.empty() && a.print.back() == L'.') a.print.pop_back();
            ok = AskRemote(a);
            answer = ok ? L"yes" : L"no";
        } else if (has(L"password") && !has(L"passphrase") && !has(L"new password")) {
            ok = PasswordFor(base_, wrong, answer);
            wrong = false;
            usedPassword_ = true;
        } else {  // of a key, or a code from a telephone
            static std::mutex m;
            static auto& known = *new std::map<std::wstring, std::wstring>;  // of keys, for the next connection; in memory only
            bool key = has(L"passphrase");
            a.wrong = !seen_.insert({prompt, true}).second;
            {
                std::lock_guard<std::mutex> l(m);
                if (ok = key && !a.wrong && known.count(prompt); ok) answer = known[prompt];
            }
            if (!ok && (ok = AskRemote(a))) {
                answer = a.answer;
                std::lock_guard<std::mutex> l(m);
                if (key) known[prompt] = answer;
            }
        }
        if (!ok) refused_ = true;
        asking_ = false;
        return ok;
    }

    Handle in_, out_, ask_, job_;
    std::thread err_, asks_;
    std::mutex lock_;
    std::string said_;
    std::wstring base_;
    std::map<std::wstring, bool> seen_;
    std::atomic<bool> stop_{false}, asking_{false}, refused_{false}, usedPassword_{false}, ended_{false};
};

// ---- SFTP ----

enum { INIT = 1, VERSION, OPEN, CLOSE, READ, WRITE, LSTAT, FSTAT, SETSTAT, FSETSTAT, OPENDIR, READDIR, REMOVE_, MKDIR, RMDIR, REALPATH, STAT, RENAME,
       STATUS = 101, HANDLE_, DATA, NAME, ATTRS, EXTENDED = 200 };
enum { FX_OK, FX_EOF, FX_NO_FILE, FX_DENIED, FX_FAILURE, FX_BAD, FX_NONE, FX_LOST, FX_UNSUPPORTED };

struct Out {
    std::string s;
    Out& U8(int v) { s += (char)v; return *this; }
    Out& U32(ull v) { for (int i = 24; i >= 0; i -= 8) s += (char)(v >> i); return *this; }
    Out& U64(ull v) { return U32(v >> 32).U32(v); }
    Out& Str(const std::string& x) { U32(x.size()); s += x; return *this; }
};
struct In {  // everything in it comes from the server, so nothing is taken for granted
    const std::string& s;
    size_t p = 0;
    bool bad = false;
    unsigned U8() { if (p + 1 > s.size()) { bad = true; return 0; } return (unsigned char)s[p++]; }
    ull U32() { ull v = 0; for (int i = 0; i < 4; ++i) v = v << 8 | U8(); return v; }
    ull U64() { ull v = U32(); return v << 32 | U32(); }
    std::string Str() {
        size_t n = (size_t)U32();
        if (bad || n > s.size() - p) { bad = true; return {}; }
        p += n;
        return s.substr(p - n, n);
    }
};
struct Attrs { ull size = 0; bool sized = false; int mode = -1; long long mtime = 0; };
Attrs ReadAttrs(In& in) {
    Attrs a;
    ull f = in.U32();
    if (f & 1) { a.size = in.U64(); a.sized = true; }
    if (f & 2) in.U64();
    if (f & 4) a.mode = (int)in.U32();
    if (f & 8) { in.U32(); a.mtime = (long long)in.U32(); }
    if (f & 0x80000000u) for (ull n = in.U32(); n-- && !in.bad;) { in.Str(); in.Str(); }
    return a;
}
bool IsKind(int mode, int kind) { return mode >= 0 && (mode & 0170000) == kind; }

class SftpClient : public RemoteFs {
public:
    explicit SftpClient(std::unique_ptr<SftpLink> l) : link_(std::move(l)) {}

    Status Begin(int timeout) {
        timeout_ = timeout;
        if (Status st = Send(Out().U8(INIT).U32(3).s)) return st;
        std::string r;
        if (Status st = Packet(r)) return st;
        In in{r};
        if (in.U8() != VERSION || in.U32() < 3 || in.bad) return Break(Nonsense());
        while (!in.bad && in.p < r.size()) {
            std::string name = in.Str(), v = in.Str();
            if (name == "posix-rename@openssh.com") posix_ = true;
        }
        timeout_ = kTimeout;
        return {};
    }

    Status Home(std::string& path) override { return Real(path); }

    Status List(const std::string& dir, std::vector<RemoteEntry>& out) override {
        std::string h, r;
        if (Status st = Open(OPENDIR, Out().Str(dir), h)) return st;
        std::vector<std::pair<ull, size_t>> links;  // the question, and the row that it is about
        std::vector<std::string> names;             // as the server writes them
        Status st;
        std::vector<ull> asked;  // the next parts are asked for while the last one is on its way
        for (bool end = false; !end || !asked.empty();) {
            while (!end && asked.size() < 4) {
                ull id;
                if ((st = Ask(READDIR, Out().Str(h), id))) return st;
                asked.push_back(id);
            }
            if (Status w = Wait(asked.front(), r)) return w;
            asked.erase(asked.begin());
            In in{r};
            unsigned kind = in.U8();
            in.U32();
            if (kind == STATUS) {
                ull code = in.U32();
                if (code != FX_EOF && !end) st = Problem(code, in.Str());
                end = true;
                continue;
            }
            if (kind != NAME) return Break(Nonsense());
            for (ull n = in.U32(); n--;) {
                std::string name = in.Str();
                in.Str();
                Attrs a = ReadAttrs(in);
                if (in.bad) return Break(Nonsense());
                if (BadRemoteName(name)) continue;
                RemoteEntry e;
                e.name = FromUtf8(name);
                e.link = IsKind(a.mode, 0120000);
                Fill(e, a);
                if (e.link) { links.push_back({0, out.size()}); names.push_back(name); }
                out.push_back(std::move(e));
            }
        }
        if (Status c = Simple(CLOSE, Out().Str(h)); broken) return c;
        if (st) return st;
        // Where the links lead to.
        std::string base = dir.back() == '/' ? dir : dir + "/";
        for (size_t from = 0; from < links.size(); from += 64) {
            size_t to = std::min(links.size(), from + 64);
            for (size_t i = from; i < to; ++i)
                if ((st = Ask(STAT, Out().Str(base + names[i]), links[i].first))) return st;
            for (size_t i = from; i < to; ++i) {
                if ((st = Wait(links[i].first, r))) return st;
                In in{r};
                if (in.U8() != ATTRS) continue;  // it leads nowhere
                in.U32();
                Attrs a = ReadAttrs(in);
                if (!in.bad) Fill(out[links[i].second], a);
            }
        }
        return {};
    }

    Status Exists(const std::string& path, bool& yes) override {
        std::string r;
        yes = false;
        if (Status st = Call(LSTAT, Out().Str(path), r)) return st;
        In in{r};
        unsigned kind = in.U8();
        in.U32();
        if ((yes = kind == ATTRS)) return {};
        ull code = in.U32();
        return code == FX_NO_FILE ? Status{} : Problem(code, in.Str());
    }

    Status Get(const std::string& path, const Sink& to) override {
        std::string h, r;
        if (Status st = Open(OPEN, Out().Str(path).U32(1).U32(0), h)) return st;
        std::vector<Part> asked;
        ull at = 0;
        Status st;
        size_t window = 4;  // grows, so that little is asked for in vain of a small file
        grace_ = 2000;
        for (bool end = false; !st && (!end || !asked.empty());) {
            while (!end && asked.size() < window) {
                Part p{0, at};
                if ((st = Ask(READ, Out().Str(h).U64(at).U32(kPart), p.id))) return st;
                asked.push_back(p);
                at += kPart;
            }
            window = std::min<size_t>(window * 2, 64);
            Part p = asked.front();
            if ((st = Wait(p.id, r))) return st;
            asked.erase(asked.begin());
            In in{r};
            unsigned kind = in.U8();
            in.U32();
            if (kind == STATUS) {
                ull code = in.U32();
                if (code != FX_EOF && !end) st = Problem(code, in.Str());
                end = true;
                continue;
            }
            std::string d = in.Str();
            if (kind != DATA || in.bad || d.size() > kPart || d.empty()) return Break(Nonsense());
            if (end) continue;  // it has grown since
            if (DWORD err = to(d.data(), d.size())) { st = {err, L""}; break; }
            if (d.size() < kPart) {  // less than asked for: go on right behind it
                for (auto& q : asked) if (Status w = Wait(q.id, r)) return w;
                asked.clear();
                at = p.at + d.size();
            }
        }
        return Drain(h, asked, st);
    }

    Status Put(const std::string& path, const Source& from) override {
        std::string h, r;
        if (Status st = Open(OPEN, Out().Str(path).U32(2 | 8 | 32).U32(0), h)) return st;  // write, create, and only if it is new
        std::vector<Part> asked;
        std::string b(kPart, '\0');
        ull at = 0;
        Status st;
        auto confirm = [&] {
            ull id = asked.front().id;
            if (Status w = Wait(id, r)) return w;
            asked.erase(asked.begin());
            return Done(r);
        };
        grace_ = 2000;
        while (!st) {
            size_t n = 0;
            if (DWORD err = from(b.data(), kPart, n)) { st = {err, L""}; break; }
            if (!n) break;
            Part p{0, at};
            if ((st = Ask(WRITE, Out().Str(h).U64(at).Str(b.substr(0, n)), p.id))) return st;
            asked.push_back(p);
            at += n;
            while (!st && asked.size() >= 64) st = confirm();
        }
        while (!st && !asked.empty()) st = confirm();
        if (broken) return st;
        if (!st && !(st = Call(FSTAT, Out().Str(h), r))) {
            In in{r};
            if (in.U8() == ATTRS) {
                in.U32();
                Attrs a = ReadAttrs(in);
                if (!in.bad && a.sized && a.size != at) st = {ERR_REMOTE, Tr(L"Not all of the file arrived on the server.")};
            }
        }
        return Drain(h, asked, st);
    }

    Status MakeDir(const std::string& p) override { return Simple(MKDIR, Out().Str(p).U32(0)); }
    Status RemoveFile(const std::string& p) override { return Simple(REMOVE_, Out().Str(p)); }
    Status RemoveDir(const std::string& p) override { return Simple(RMDIR, Out().Str(p)); }
    Status Rename(const std::string& from, const std::string& to, bool replace) override {
        if (replace && posix_) return Simple(EXTENDED, Out().Str("posix-rename@openssh.com").Str(from).Str(to));
        return Simple(RENAME, Out().Str(from).Str(to));
    }
    void SetMeta(const std::string& p, const FILETIME* m, int mode) override {
        long long t = m ? ((long long)m->dwHighDateTime << 32 | m->dwLowDateTime) / 10000000 - 11644473600ll : 0;
        bool timed = t > 0 && t < 0x100000000ll;
        Out a;
        a.Str(p).U32((mode >= 0 ? 4u : 0u) | (timed ? 8u : 0u));
        if (mode >= 0) a.U32((ull)(mode & 07777));
        if (timed) a.U32((ull)t).U32((ull)t);
        Simple(SETSTAT, a);
    }
    Status Ping() override { std::string p; return Real(p); }

private:
    static constexpr size_t kPart = 32768;  // every server takes that much
    static constexpr int kTimeout = 30000;
    struct Part { ull id, at; };

    Status Break(Status st) { broken = true; return st; }
    static void Fill(RemoteEntry& e, const Attrs& a) {
        bool dir = IsKind(a.mode, 0040000);
        e.size = dir ? 0 : a.size;
        e.sized = a.sized;
        e.mtime = FromUnix(a.mtime);
        e.mode = a.mode < 0 ? -1 : a.mode & 07777;
        e.attr = dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    }

    Status Send(const std::string& body) {
        if (broken) return Lost();
        std::string s = Out().U32(body.size()).s + body;
        Status st = link_->Write(s.data(), s.size(), {cancel, timeout_, grace_});
        return st ? Break(st) : st;
    }
    Status Packet(std::string& r) {
        for (;;) {
            if (in_.size() - at_ >= 4) {
                std::string head = in_.substr(at_, 4);
                size_t n = (size_t)In{head}.U32();
                if (!n || n > 1 << 20) return Break(Nonsense());
                if (in_.size() - at_ >= n + 4) {
                    r.assign(in_, at_ + 4, n);
                    at_ += n + 4;
                    if (at_ == in_.size()) { in_.clear(); at_ = 0; }
                    else if (at_ > 1 << 20) { in_.erase(0, at_); at_ = 0; }
                    return {};
                }
            }
            size_t was = in_.size(), got = 0;
            in_.resize(was + 65536);
            Status st = broken ? Lost() : link_->Read(in_.data() + was, 65536, got, {cancel, timeout_, grace_});
            in_.resize(was + got);
            if (st) return Break(st);
            if (!got) return Break(Lost());
        }
    }
    Status Ask(int kind, const Out& body, ull& id) {
        id = ++id_;
        return Send(Out().U8(kind).U32(id).s + body.s);
    }
    Status Wait(ull id, std::string& r) {
        if (auto i = early_.find(id); i != early_.end()) {
            r = std::move(i->second);
            early_.erase(i);
            return {};
        }
        for (;;) {
            if (Status st = Packet(r)) return st;
            In in{r};
            in.U8();
            ull got = in.U32();
            if (in.bad) return Break(Nonsense());
            if (got == id) return {};
            if (got > id_ || early_.size() > 256) return Break(Nonsense());
            early_[got] = std::move(r);
        }
    }
    Status Call(int kind, const Out& body, std::string& r) {
        ull id;
        if (Status st = Ask(kind, body, id)) return st;
        return Wait(id, r);
    }
    static Status Problem(ull code, const std::string& said) {
        switch (code) {
            case FX_OK: return {};
            case FX_NO_FILE: return {ERROR_FILE_NOT_FOUND, L""};
            case FX_DENIED: return {ERROR_ACCESS_DENIED, Tr(L"The server does not allow this.")};
            case FX_UNSUPPORTED: return {ERROR_NOT_SUPPORTED, L""};
        }
        return Refused(said == "Failure" ? L"" : FromUtf8(said));  // that is all that most of them say
    }
    Status Done(const std::string& r) {
        In in{r};
        unsigned kind = in.U8();
        in.U32();
        ull code = in.U32();
        if (kind != STATUS || in.bad) return Break(Nonsense());
        return Problem(code, in.Str());
    }
    Status Simple(int kind, const Out& body) {
        std::string r;
        if (Status st = Call(kind, body, r)) return st;
        return Done(r);
    }
    Status Open(int kind, const Out& body, std::string& h) {
        std::string r;
        if (Status st = Call(kind, body, r)) return st;
        In in{r};
        unsigned k = in.U8();
        in.U32();
        if (k == STATUS) {
            ull c = in.U32();
            Status st = Problem(c, in.Str());
            return st ? st : Break(Nonsense());
        }
        h = in.Str();
        return k != HANDLE_ || in.bad ? Break(Nonsense()) : Status{};
    }
    // Ends a transfer: collects the answers that are still on the way and closes the file. A cancel does not stop
    // this, as the connection is of no use without it, but then there is not much time.
    Status Drain(const std::string& h, const std::vector<Part>& asked, const Status& st) {
        grace_ = 0;
        if (broken) return st;
        auto* c = cancel;
        cancel = nullptr;
        ULONGLONG until = GetTickCount64() + (st ? 4000 : 60000);
        auto left = [&] { ULONGLONG now = GetTickCount64(); return now < until ? (int)(until - now) : 1; };
        Status end;
        std::string r;
        for (auto& p : asked) {
            timeout_ = left();
            if ((end = Wait(p.id, r))) break;
        }
        timeout_ = left();
        if (!end) end = Simple(CLOSE, Out().Str(h));  // a full disk may show only now
        timeout_ = kTimeout;
        cancel = c;
        return st ? st : end;
    }
    Status Real(std::string& out) {
        std::string r;
        if (Status st = Call(REALPATH, Out().Str("."), r)) return st;
        In in{r};
        unsigned kind = in.U8();
        in.U32();
        if (kind == STATUS) { ull c = in.U32(); Status st = Problem(c, in.Str()); return st ? st : Break(Nonsense()); }
        if (kind != NAME || in.U32() < 1) return Break(Nonsense());
        out = in.Str();
        return in.bad ? Break(Nonsense()) : Status{};
    }

    std::unique_ptr<SftpLink> link_;
    std::string in_;
    size_t at_ = 0;
    std::map<ull, std::string> early_;  // answers that came before those waited for
    ull id_ = 0;
    int timeout_ = kTimeout, grace_ = 0;
    bool posix_ = false;
};

std::wstring SshExe() {
    wchar_t sys[MAX_PATH] = L"";
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring p = std::wstring(sys) + L"\\OpenSSH\\ssh.exe";
    return GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES ? L"" : p;
}

// The name of a file in an option: in quotes of its own, and a % would stand for something.
std::wstring Quoted(const std::wstring& p) {
    std::wstring s = L"\\\"";
    for (wchar_t c : p) { s += c == L'\\' ? L'/' : c; if (c == L'%') s += c; }
    return s + L"\\\"";
}

}  // namespace

std::unique_ptr<RemoteFs> StartSftp(std::unique_ptr<SftpLink> link, const std::atomic<bool>* cancel, int timeout, Status& st) {
    auto c = std::make_unique<SftpClient>(std::move(link));
    c->cancel = cancel;
    st = c->Begin(timeout);
    return c;
}
std::unique_ptr<SftpLink> RunSftp(const std::wstring& cmd, Status& st) {
    auto l = std::make_unique<ProcessLink>();
    st = l->Start(cmd, L"");
    return l;
}

std::unique_ptr<RemoteFs> ConnectSftp(const std::wstring& base, const std::atomic<bool>* cancel, Status& st) {
    RemoteAddress a;
    ParseRemote(base, a);
    if (testSftpLink) return StartSftp(testSftpLink(), cancel, 30000, st);
    std::wstring exe = SshExe();
    if (exe.empty()) {
        st = {ERR_REMOTE_MISSING, Tr(L"SFTP needs the OpenSSH client of Windows. Install it in the Windows settings under Optional features.")};
        return nullptr;
    }
    if (!a.user.empty() && a.user.back() == L'\\') { st = {ERROR_INVALID_NAME, Tr(L"This is not a valid address of a server.")}; return nullptr; }
    std::wstring key = GetRemoteServer(base).keyFile, hosts = KnownHostsFile(), cmd = L"\"" + exe + L"\" -T -x -a";
    // The user's own file is read as well, so that servers known to ssh are known here; new ones go to the first.
    if (!hosts.empty()) cmd += L" -o \"UserKnownHostsFile=" + Quoted(hosts) + L" ~/.ssh/known_hosts\"";
    for (auto* o : {L"StrictHostKeyChecking=ask", L"NumberOfPasswordPrompts=1", L"ConnectTimeout=20", L"ServerAliveInterval=15", L"ServerAliveCountMax=3",
                    L"ClearAllForwardings=yes", L"PermitLocalCommand=no", L"RemoteCommand=none", L"RequestTTY=no", L"LogLevel=INFO", L"BatchMode=no"})
        cmd += std::wstring(L" -o ") + o;
    if (!key.empty() && key.find(L'"') == std::wstring::npos) cmd += L" -o \"IdentityFile=" + Quoted(key) + L"\"";
    if (!a.user.empty()) cmd += L" -l \"" + a.user + L"\"";
    if (a.port != 22) cmd += L" -p " + std::to_wstring(a.port);  // else the one that ~/.ssh/config names
    cmd += L" -s " + (a.host[0] == L'[' ? a.host.substr(1, a.host.size() - 2) : a.host) + L" sftp";

    bool wrong = false;
    for (int turn = 0;; ++turn) {
        auto link = std::make_unique<ProcessLink>();
        link->wrong = wrong;
        ProcessLink* l = link.get();
        if ((st = l->Start(cmd, base))) return nullptr;
        auto fs = StartSftp(std::move(link), cancel, 60000, st);
        if (!st) {
            if (l->usedPassword()) PasswordWorked(base);
            return fs;
        }
        if (st.code == ERROR_NETNAME_DELETED) st = l->Why();
        wrong = l->usedPassword();
        if (st.code != ERR_REMOTE_LOGIN || !wrong || turn >= 3) return nullptr;
    }
}

bool AnswerSsh(int& exitCode) {
    wchar_t name[200];
    DWORD len = GetEnvironmentVariableW(kPipeVar, name, 200);
    if (!len || len >= 200) return false;
    exitCode = 1;
    int n = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &n);
    std::string q = args && n > 1 ? ToUtf8(args[1]) : "", r;
    q += '\0';
    HANDLE h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;
    DWORD k = 0;
    char b[4096];
    if (WriteFile(h, q.data(), (DWORD)q.size(), &k, nullptr))
        while (r.find('\0') == std::string::npos && ReadFile(h, b, sizeof b, &k, nullptr) && k) r.append(b, k);
    CloseHandle(h);
    size_t z = r.find('\0');
    if (z == std::string::npos || r[0] != '+') return true;
    std::string out = r.substr(1, z - 1) + "\n";
    if (WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), out.data(), (DWORD)out.size(), &k, nullptr)) exitCode = 0;
    SecureZeroMemory(out.data(), out.size());
    SecureZeroMemory(r.data(), r.size());
    return true;
}

}  // namespace core
