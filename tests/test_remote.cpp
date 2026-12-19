// Talks with servers that live in this program: FTP and FTPS on 127.0.0.1, and SFTP without any network.
// Nothing here leaves the computer. Local files are in a new folder under %TEMP%, which is removed at the end.
#include <winsock2.h>
#include <ws2tcpip.h>

#define SECURITY_WIN32
#include <subauth.h>
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <ncrypt.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "core/ftp.h"
#include "core/path_util.h"
#include "core/remote.h"
#include "core/remote_ops.h"
#include "core/sftp.h"
#include "core/zip.h"

using namespace core;
extern unsigned long long testFreeSpace;
using std::string;
using std::wstring;
namespace core { extern std::function<std::unique_ptr<SftpLink>()> testSftpLink; }
static int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #x); fflush(stdout); } } while (0)

// ---- The files of a server ----

struct Item { bool dir = false, link = false; string data; int mode = 0644; bool linkDir = false; };
struct Disk {
    std::mutex m;
    std::map<string, Item> f;
    bool has(const string& p) { std::lock_guard<std::mutex> l(m); return f.count(p); }
    string get(const string& p) { std::lock_guard<std::mutex> l(m); return f.count(p) ? f[p].data : "<none>"; }
    void put(const string& p, const string& d, int mode = 0644) { std::lock_guard<std::mutex> l(m); f[p] = {false, false, d, mode, false}; }
    void dir(const string& p) { std::lock_guard<std::mutex> l(m); f[p] = {true, false, "", 0755, false}; }
    void link(const string& p, bool toDir) { std::lock_guard<std::mutex> l(m); f[p] = {false, true, "", 0777, toDir}; }
    int temps() { std::lock_guard<std::mutex> l(m); int n = 0; for (auto& [p, i] : f) n += p.find("~hdir") != string::npos; return n; }
    // With m held:
    bool isDir(const string& p) { return p == "/" || (f.count(p) && (f[p].dir || f[p].linkDir)); }
    static string up(const string& p) { size_t i = p.rfind('/'); return i ? p.substr(0, i) : "/"; }
    static string leaf(const string& p) { return p.substr(p.rfind('/') + 1); }
    std::vector<std::pair<string, Item>> in(const string& d) {
        std::vector<std::pair<string, Item>> v;
        for (auto& [p, i] : f) if (p != "/" && up(p) == d) v.push_back({leaf(p), i});
        return v;
    }
    bool empty(const string& d) { return in(d).empty(); }
    void move(const string& a, const string& b) {
        std::map<string, Item> n;
        for (auto& [p, i] : f) n[p == a || p.rfind(a + "/", 0) == 0 ? b + p.substr(a.size()) : p] = i;
        f = n;
    }
};

// ---- FTP ----

static PCCERT_CONTEXT MakeCert(const wchar_t* key) {  // for "elsewhere.test", so neither the name nor the issuer is right
    NCRYPT_PROV_HANDLE p = 0;
    NCRYPT_KEY_HANDLE k = 0;
    NCryptOpenStorageProvider(&p, MS_KEY_STORAGE_PROVIDER, 0);
    if (NCryptCreatePersistedKey(p, &k, BCRYPT_RSA_ALGORITHM, key, 0, NCRYPT_OVERWRITE_KEY_FLAG)) return nullptr;
    DWORD bits = 2048;
    NCryptSetProperty(k, NCRYPT_LENGTH_PROPERTY, (PBYTE)&bits, sizeof bits, 0);
    if (NCryptFinalizeKey(k, 0)) return nullptr;
    BYTE name[128];
    DWORD n = sizeof name;
    CertStrToNameW(X509_ASN_ENCODING, L"CN=elsewhere.test", CERT_X500_NAME_STR, nullptr, name, &n, nullptr);
    CERT_NAME_BLOB blob{n, name};
    CRYPT_KEY_PROV_INFO info{};
    info.pwszContainerName = const_cast<wchar_t*>(key);
    info.pwszProvName = const_cast<wchar_t*>(MS_KEY_STORAGE_PROVIDER);
    CRYPT_ALGORITHM_IDENTIFIER alg{};
    char oid[] = szOID_RSA_SHA256RSA;
    alg.pszObjId = oid;
    PCCERT_CONTEXT c = CertCreateSelfSignCertificate(k, &blob, 0, &info, &alg, nullptr, nullptr, nullptr);
    NCryptFreeObject(k);
    NCryptFreeObject(p);
    return c;
}
static void DropKey(const wchar_t* key) {
    NCRYPT_PROV_HANDLE p = 0;
    NCRYPT_KEY_HANDLE k = 0;
    NCryptOpenStorageProvider(&p, MS_KEY_STORAGE_PROVIDER, 0);
    if (!NCryptOpenKey(p, &k, key, 0, 0)) NCryptDeleteKey(k, 0);
    NCryptFreeObject(p);
}

struct Sock {  // the side of the server, blocking
    SOCKET s = INVALID_SOCKET;
    bool tls = false;
    CtxtHandle ctx{};
    SecPkgContext_StreamSizes z{};
    string in, plain;
    ~Sock() { close(); }
    void close() {
        if (tls) DeleteSecurityContext(&ctx);
        if (s != INVALID_SOCKET) closesocket(s);
        s = INVALID_SOCKET;
        tls = false;
    }
    bool raw(const char* p, size_t n) {
        while (n) { int k = ::send(s, p, (int)n, 0); if (k <= 0) return false; p += k; n -= (size_t)k; }
        return true;
    }
    bool more() { char b[16384]; int k = ::recv(s, b, sizeof b, 0); if (k <= 0) return false; in.append(b, (size_t)k); return true; }
    bool accept(CredHandle* cred) {
        bool has = false;
        for (;;) {
            if (in.empty() && !more()) return false;
            SecBuffer ib[2] = {{(ULONG)in.size(), SECBUFFER_TOKEN, in.data()}, {0, SECBUFFER_EMPTY, nullptr}}, ob{0, SECBUFFER_TOKEN, nullptr};
            SecBufferDesc id{SECBUFFER_VERSION, 2, ib}, od{SECBUFFER_VERSION, 1, &ob};
            ULONG a = 0;
            TimeStamp t;
            SECURITY_STATUS r = AcceptSecurityContext(cred, has ? &ctx : nullptr, &id, ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM | ASC_REQ_CONFIDENTIALITY, 0, &ctx, &od, &a, &t);
            if (r == SEC_E_INCOMPLETE_MESSAGE) { if (!more()) return false; continue; }
            if (ob.pvBuffer) { raw((char*)ob.pvBuffer, ob.cbBuffer); FreeContextBuffer(ob.pvBuffer); }
            if (r != SEC_E_OK && r != SEC_I_CONTINUE_NEEDED) return false;
            has = true;
            if (ib[1].BufferType == SECBUFFER_EXTRA) in.erase(0, in.size() - ib[1].cbBuffer); else in.clear();
            if (r == SEC_E_OK) break;
        }
        tls = true;
        return QueryContextAttributesW(&ctx, SECPKG_ATTR_STREAM_SIZES, &z) == SEC_E_OK;
    }
    bool send(const string& d) {
        if (!tls) return raw(d.data(), d.size());
        for (size_t i = 0; i < d.size();) {
            size_t n = std::min<size_t>(d.size() - i, z.cbMaximumMessage);
            string o(z.cbHeader + n + z.cbTrailer, '\0');
            memcpy(o.data() + z.cbHeader, d.data() + i, n);
            SecBuffer b[4] = {{z.cbHeader, SECBUFFER_STREAM_HEADER, o.data()}, {(ULONG)n, SECBUFFER_DATA, o.data() + z.cbHeader}, {z.cbTrailer, SECBUFFER_STREAM_TRAILER, o.data() + z.cbHeader + n}, {}};
            SecBufferDesc dd{SECBUFFER_VERSION, 4, b};
            if (EncryptMessage(&ctx, 0, &dd, 0) != SEC_E_OK || !raw(o.data(), b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer)) return false;
            i += n;
        }
        return true;
    }
    // Appends what comes to plain. false: the end.
    bool recv() {
        if (!tls) { string keep = std::move(in); in.clear(); if (keep.empty() && !more()) return false; plain += keep + in; in.clear(); return true; }
        for (;;) {
            if (in.empty() && !more()) return false;
            SecBuffer b[4] = {{(ULONG)in.size(), SECBUFFER_DATA, in.data()}, {}, {}, {}};
            SecBufferDesc d{SECBUFFER_VERSION, 4, b};
            SECURITY_STATUS r = DecryptMessage(&ctx, &d, 0, nullptr);
            if (r == SEC_E_INCOMPLETE_MESSAGE) { if (!more()) return false; continue; }
            if (r != SEC_E_OK) return false;
            string rest, got;
            for (auto& x : b) {
                if (x.BufferType == SECBUFFER_DATA) got.append((char*)x.pvBuffer, x.cbBuffer);
                if (x.BufferType == SECBUFFER_EXTRA) rest = in.substr(in.size() - x.cbBuffer);
            }
            in = rest;
            plain += got;
            if (!got.empty()) return true;
        }
    }
    bool line(string& l) {
        for (size_t e; ; ) {
            if ((e = plain.find("\r\n")) != string::npos) { l = plain.substr(0, e); plain.erase(0, e + 2); return true; }
            if (!recv()) return false;
        }
    }
};

struct Ftp {
    Disk disk;
    PCCERT_CONTEXT cert = nullptr;   // set: offers TLS
    PCCERT_CONTEXT dataCert = nullptr;
    string pass = "secret";
    bool mlsd = true, utf8 = true, listDashA = true, strictRename = false, wrongIp = true, inject = false;
    std::atomic<long long> cutAfter{-1};   // ends the next transfer after that many bytes, with all connections
    std::atomic<bool> shortFile{false};    // sends half of a file and says that it is complete
    std::atomic<bool> loseBytes{false};    // keeps half of an upload and says that it is complete
    std::atomic<bool> stall{false};        // answers nothing any more
    std::atomic<bool> slow{false};         // sends without an end, slowly
    std::atomic<int> logins{0}, clearPass{0}, stors{0};
    int port = 0;
    std::mutex lm;
    std::vector<string> log;

    SOCKET ls = INVALID_SOCKET;
    CredHandle cred{}, dataCred{};
    static SOCKET listenOn(int& port) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s, (sockaddr*)&a, sizeof a);
        listen(s, 8);
        int n = sizeof a;
        getsockname(s, (sockaddr*)&a, &n);
        port = ntohs(a.sin_port);
        return s;
    }
    static void acquire(PCCERT_CONTEXT c, CredHandle& out) {
        SCHANNEL_CRED sc{};
        sc.dwVersion = SCHANNEL_CRED_VERSION;
        sc.cCreds = 1;
        sc.paCred = &c;
        TimeStamp t;
        SECURITY_STATUS r = AcquireCredentialsHandleW(nullptr, const_cast<wchar_t*>(UNISP_NAME_W), SECPKG_CRED_INBOUND, nullptr, &sc, nullptr, nullptr, &out, &t);
        if (r != SEC_E_OK) printf("no TLS for the test server: %lx\n", r);
    }
    wstring start() {
        if (cert) acquire(cert, cred), dataCred = cred;
        if (dataCert) acquire(dataCert, dataCred);
        ls = listenOn(port);
        std::thread([this] {
            for (;;) {
                SOCKET c = accept(ls, nullptr, nullptr);
                if (c == INVALID_SOCKET) return;
                std::thread([this, c] { serve(c); }).detach();
            }
        }).detach();
        return L"127.0.0.1:" + std::to_wstring(port);
    }
    bool said(const string& s) { std::lock_guard<std::mutex> l(lm); return std::any_of(log.begin(), log.end(), [&](auto& x) { return x.find(s) != string::npos; }); }

    void serve(SOCKET c) {
        Sock k;
        k.s = c;
        SOCKET dl = INVALID_SOCKET;
        bool in = false, prot = false;
        string cwd = "/home", from, l;
        auto say = [&](const string& s) { while (stall) Sleep(20); k.send(s + "\r\n"); };
        auto full = [&](const string& a) { return a.empty() ? cwd : a[0] == '/' ? (a.size() > 1 && a.back() == '/' ? a.substr(0, a.size() - 1) : a) : (cwd == "/" ? "/" : cwd + "/") + a; };
        say("220-Welcome\r\n 221 not the end\r\n2201 neither\r\n220 ready");
        while (k.line(l)) {
            { std::lock_guard<std::mutex> g(lm); log.push_back(l); }
            size_t sp = l.find(' ');
            string cmd = l.substr(0, sp), arg = sp == string::npos ? "" : l.substr(sp + 1);
            auto data = [&](Sock& d, const string& ok) {
                say("150 " + ok);
                d.s = accept(dl, nullptr, nullptr);
                closesocket(dl);
                dl = INVALID_SOCKET;
                return !prot || d.accept(&dataCred);
            };
            auto sendAll = [&](const string& s) {
                Sock d;
                if (!data(d, "coming")) return say("425 no TLS");
                size_t n = s.size();
                if (cutAfter >= 0) { n = std::min<size_t>(n, (size_t)cutAfter.exchange(-1)); d.send(s.substr(0, n)); k.close(); return; }
                if (slow) { for (size_t i = 0; i < 400 && d.raw("x", 1); ++i) Sleep(50); return say("426 gone"); }
                d.send(shortFile ? s.substr(0, n / 2) : s);
                // Ends without the announcement of TLS, as some servers do.
                shutdown(d.s, SD_SEND);
                d.close();
                say("226 done");
            };
            if (cmd == "AUTH") {
                if (!cert) { say("502 no"); continue; }
                say(inject ? "234 go\r\n230 already in" : "234 go");
                if (!k.accept(&cred)) return;
            } else if (cmd == "USER") say("331 password");
            else if (cmd == "PASS") {
                if (!k.tls) ++clearPass;
                ++logins;
                in = arg == pass;
                say(in ? "230 in" : "530 Login incorrect for secret user");
            } else if (!in) say("530 not logged in");
            else if (cmd == "PBSZ") say("200 ok");
            else if (cmd == "PROT") { prot = arg == "P"; say("200 ok"); }
            else if (cmd == "FEAT") say(string("211-Features\r\n") + (mlsd ? " MLST type*;size*;modify*;\r\n" : "") + (utf8 ? " UTF8\r\n" : "") + " SIZE\r\n MFMT\r\n211 End");
            else if (cmd == "OPTS" || cmd == "TYPE" || cmd == "NOOP" || cmd == "MFMT") say("200 ok");
            else if (cmd == "SYST") say("215 UNIX Type: L8");
            else if (cmd == "PWD") say("257 \"" + cwd + "\" is it");
            else if (cmd == "QUIT") { say("221 bye"); return; }
            else if (cmd == "PASV" || cmd == "EPSV") {
                if (dl != INVALID_SOCKET) closesocket(dl);
                int p;
                dl = listenOn(p);
                if (cmd == "EPSV") say("229 ok (|||" + std::to_string(p) + "|)");
                else say("227 ok (" + string(wrongIp ? "10,1,2,3" : "127,0,0,1") + "," + std::to_string(p / 256) + "," + std::to_string(p % 256) + ")");
            } else if (cmd == "CWD") {
                bool ok;
                { std::lock_guard<std::mutex> g(disk.m); ok = disk.isDir(full(arg)); }
                if (ok) cwd = full(arg);
                say(ok ? "250 ok" : "550 No such folder");
            } else if (cmd == "MLSD" || cmd == "LIST") {
                if (cmd == "MLSD" && !mlsd) { say("500 what"); continue; }
                if (arg == "-a" && !listDashA) { say("550 -a: no such file"); continue; }
                string s;
                {
                    std::lock_guard<std::mutex> g(disk.m);
                    if (cmd == "MLSD") s = "type=cdir;modify=20240102030405; .\r\n";
                    for (auto& [n, i] : disk.in(cwd)) {
                        if (cmd == "MLSD") s += string("type=") + (i.dir ? "dir" : i.link ? "OS.unix=slink:/x" : "file") + ";size=" + std::to_string(i.data.size()) + ";modify=20240102030405;UNIX.mode=0644; " + n + "\r\n";
                        else s += string(i.dir ? "drwxr-xr-x" : i.link ? "lrwxrwxrwx" : "-rw-r--r--") + "   1 me us " + std::to_string(i.data.size()) + " Jan  2  2024 " + n + (i.link ? " -> /x" : "") + "\r\n";
                    }
                }
                sendAll(s);
            } else if (cmd == "MLST") say(!mlsd ? "500 what" : disk.has(full(arg)) ? "250-here\r\n type=file; " + arg + "\r\n250 End" : "550 no such thing");
            else if (cmd == "SIZE") say(disk.has(full(arg)) ? "213 " + std::to_string(disk.get(full(arg)).size()) : "550 no");
            else if (cmd == "RETR") { if (disk.has(full(arg))) sendAll(disk.get(full(arg))); else say("550 No such file"); }
            else if (cmd == "STOR") {
                ++stors;
                Sock d;
                string p = full(arg);
                if (!data(d, "send")) { say("425 no TLS"); continue; }
                disk.put(p, "");
                long long cut = cutAfter;
                bool dead = false;
                while (d.recv()) {
                    if (cut >= 0 && (long long)d.plain.size() > cut) { dead = true; break; }
                    if (slow) Sleep(20);
                }
                disk.put(p, dead || loseBytes ? d.plain.substr(0, d.plain.size() / 2) : d.plain);
                if (dead) { cutAfter = -1; d.close(); k.close(); return; }
                d.close();
                say("226 done");
            } else if (cmd == "MKD") {
                bool was = disk.has(full(arg));
                if (!was) disk.dir(full(arg));
                say(was ? "550 exists" : "257 made");
            } else if (cmd == "DELE" || cmd == "RMD") {
                std::lock_guard<std::mutex> g(disk.m);
                string p = full(arg);
                bool ok = disk.f.count(p) && disk.f[p].dir == (cmd == "RMD") && (cmd == "DELE" || disk.empty(p));
                if (ok) disk.f.erase(p);
                say(ok ? "250 gone" : "550 cannot");
            } else if (cmd == "RNFR") { from = full(arg); say(disk.has(from) ? "350 to?" : "550 no"); }
            else if (cmd == "RNTO") {
                string to = full(arg);
                if (strictRename && disk.has(to)) { say("550 exists"); continue; }
                std::lock_guard<std::mutex> g(disk.m);
                disk.f.erase(to);
                disk.move(from, to);
                say("250 ok");
            } else if (cmd == "SITE") say("200 ok");
            else say("502 no");
        }
    }
};

// ---- SFTP ----

struct Sftp : SftpLink {
    Disk& disk;
    bool posix = true;
    size_t most = 1 << 20;            // of one READ
    string out;
    long long cutAfter = -1, written = 0;
    string evil;                      // sent in place of an answer
    bool stall = false, dead = false;
    int handles = 0;
    std::map<string, string> open;    // handle -> path, "" once a folder was read
    string in;
    explicit Sftp(Disk& d) : disk(d) {}

    static string u32(unsigned long long v) { string s; for (int i = 24; i >= 0; i -= 8) s += (char)(v >> i); return s; }
    static string str(const string& s) { return u32(s.size()) + s; }
    static unsigned long long num(const string& s, size_t& p, int n = 4) { unsigned long long v = 0; while (n--) v = v << 8 | (unsigned char)s[p++]; return v; }
    static string text(const string& s, size_t& p) { size_t n = (size_t)num(s, p); p += n; return s.substr(p - n, n); }
    void send(const string& b) { out += u32(b.size()) + b; }
    void status(const string& id, int c) { send((char)101 + id + u32((unsigned)c) + str("Failure") + str("")); }
    static string attrs(const Item& i, bool follow) {
        int mode = i.dir || (follow && i.linkDir) ? 0040755 : i.link ? 0120777 : 0100000 | i.mode;
        return u32(1 | 4 | 8) + u32(0) + u32(i.data.size()) + u32((unsigned)mode) + u32(1704164645) + u32(1704164645);
    }

    Status Write(const char* p, size_t n, const Patience&) override {
        if (dead) return {ERROR_NETNAME_DELETED, L""};
        in.append(p, n);
        while (in.size() >= 4) {
            size_t at = 0, len = (size_t)num(in, at);
            if (in.size() < len + 4) break;
            string m = in.substr(4, len);
            in.erase(0, len + 4);
            handle(m);
        }
        return {};
    }
    Status Read(char* to, size_t n, size_t& got, const Patience& p) override {
        got = 0;
        for (int waited = 0; stall; Sleep(10), waited += 10) {
            if (p.cancel && *p.cancel) return {ERROR_CANCELLED, L""};
            if (waited > 1000) return {ERROR_SEM_TIMEOUT, L""};
        }
        if (dead && out.empty()) return {ERROR_NETNAME_DELETED, L""};
        got = std::min({n, out.size(), (size_t)7001});  // in odd pieces
        memcpy(to, out.data(), got);
        out.erase(0, got);
        return {};
    }
    void handle(const string& m) {
        int t = (unsigned char)m[0];
        if (t == 1) return send((char)2 + u32(3) + (posix ? str("posix-rename@openssh.com") + str("1") : ""));
        string id = m.substr(1, 4);
        if (!evil.empty()) { out += evil; return; }
        size_t p = 5;
        std::lock_guard<std::mutex> g(disk.m);
        auto& f = disk.f;
        string a = text(m, p);
        switch (t) {
            case 3: {
                unsigned flags = (unsigned)num(m, p);
                if (flags & 8) { if (f.count(a) && (flags & 32)) return status(id, 4); f[a] = {}; }
                else if (!f.count(a)) return status(id, 2);
                string h = "h" + std::to_string(++handles);
                open[h] = a;
                return send((char)102 + id + str(h));
            }
            case 4: return status(id, open.erase(a) ? 0 : 4);
            case 5: {
                size_t at = (size_t)num(m, p, 8), n = std::min((size_t)num(m, p), most);
                string& d = f[open[a]].data;
                if (cutAfter >= 0 && (long long)at >= cutAfter) { dead = true; return; }
                return at >= d.size() ? status(id, 1) : send((char)103 + id + str(d.substr(at, n)));
            }
            case 6: {
                size_t at = (size_t)num(m, p, 8);
                string b = text(m, p);
                string& d = f[open[a]].data;
                written += (long long)b.size();
                if (cutAfter >= 0 && written >= cutAfter) { dead = true; return; }
                if (d.size() < at + b.size()) d.resize(at + b.size());
                d.replace(at, b.size(), b);
                return status(id, 0);
            }
            case 7: case 17: {
                if (a == "/") return send((char)105 + id + attrs({true, false, "", 0755, false}, true));
                if (!f.count(a)) return status(id, 2);
                return send((char)105 + id + attrs(f[a], t == 17));
            }
            case 8: return send((char)105 + id + attrs(f[open[a]], true));
            case 9: f[a].mode = (int)(m.size() > p + 8 ? 0600 : f[a].mode); return status(id, 0);
            case 11: {
                if (!disk.isDir(a)) return status(id, 2);
                string h = "d" + std::to_string(++handles);
                open[h] = a;
                return send((char)102 + id + str(h));
            }
            case 12: {
                if (open[a].empty()) return status(id, 1);
                auto v = disk.in(open[a]);
                open[a].clear();
                string s = (char)104 + id + u32(v.size() + 2) + str(".") + str("") + attrs({true, false, "", 0755, false}, false) + str("..") + str("") + attrs({true, false, "", 0755, false}, false);
                for (auto& [n, i] : v) s += str(n) + str("long") + attrs(i, false);
                return send(s);
            }
            case 13: if (!f.count(a) || f[a].dir) return status(id, 4); f.erase(a); return status(id, 0);
            case 14: if (f.count(a)) return status(id, 4); f[a] = {true, false, "", 0755, false}; return status(id, 0);
            case 15: if (!f.count(a) || !disk.empty(a)) return status(id, 4); f.erase(a); return status(id, 0);
            case 16: return send((char)104 + id + u32(1) + str("/home") + str("") + u32(0));
            case 18: { string b = text(m, p); if (f.count(b)) return status(id, 4); disk.move(a, b); return status(id, 0); }
            case 200: { string x = text(m, p), y = text(m, p); if (a != "posix-rename@openssh.com") return status(id, 8); f.erase(y); disk.move(x, y); return status(id, 0); }
        }
        status(id, 8);
    }
};

// ---- Help ----

static wstring root;
static wstring P(const wchar_t* s) { return root + L"\\" + s; }
static void Put(const wstring& p, const string& t) {
    HANDLE h = CreateFileW(ToApiPath(p).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD n;
    WriteFile(h, t.data(), (DWORD)t.size(), &n, nullptr);
    CloseHandle(h);
}
static string Get(const wstring& p) {
    HANDLE h = CreateFileW(ToApiPath(p).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "<none>";
    string s(GetFileSize(h, nullptr), '\0');
    DWORD n;
    ReadFile(h, s.data(), (DWORD)s.size(), &n, nullptr);
    CloseHandle(h);
    return s;
}
static std::vector<wstring> Names(const wstring& d) {
    std::vector<wstring> v;
    for (auto& e : ListDirectory(d, {true, false}).entries) v.push_back(e.name);
    std::sort(v.begin(), v.end());
    return v;
}
static void Wipe(const wstring& d) {
    for (auto& e : ListDirectory(d, {true, false}).entries) {
        wstring p = JoinPath(d, e.name);
        if (e.isDir()) Wipe(p);
        else { SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileW(ToApiPath(p).c_str()); }
    }
    RemoveDirectoryW(ToApiPath(d).c_str());
}
static string Big(size_t n) {
    string s(n, '\0');
    unsigned x = 12345;
    for (auto& c : s) { x = x * 1103515245 + 12345; c = (char)(x >> 16); }
    return s;
}

struct Asked {
    int password = 0, wrong = 0, cert = 0, plain = 0;
    wstring answer = L"secret", print, text;
    bool trust = true, plainOk = true;
} asked;

// ---- Tests ----

static void Paths() {
    CHECK(IsRemote(L"sftp://h/x") && IsRemote(L"ftp://h") && IsRemote(L"ftps://h") && !IsRemote(L"C:\\x") && !IsRemote(L"http://h/") && !IsRemote(L"sftp:/h"));
    CHECK(NormalizePath(L"SFTP://me@HOST:22/a//b/../c/") == L"sftp://me@host/a/c");
    CHECK(NormalizePath(L"sftp://h") == L"sftp://h");
    CHECK(NormalizePath(L"sftp://me:pw@h/a") == L"sftp://me@h/a");  // a password never gets into the history
    CHECK(NormalizePath(L"ftp://h/../../x") == L"ftp://h/x");
    CHECK(NormalizePath(L"d", L"sftp://h/a") == L"sftp://h/a/d" && NormalizePath(L"..", L"sftp://h/a/b") == L"sftp://h/a" && NormalizePath(L"/etc", L"sftp://h/a") == L"sftp://h/etc");
    CHECK(NormalizePath(L"C:\\x", L"sftp://h/a") == L"C:\\x");
    CHECK(ParentPath(L"sftp://h/a/b") == L"sftp://h/a" && ParentPath(L"sftp://h/a") == L"sftp://h/" && IsRoot(L"sftp://h/"));
    CHECK(LeafName(L"sftp://h/a/b.txt") == L"b.txt" && JoinPath(L"sftp://h/", L"a") == L"sftp://h/a" && JoinPath(L"sftp://h/a", L"b") == L"sftp://h/a/b");
    CHECK(!SamePath(L"sftp://h/A", L"sftp://h/a") && SamePath(L"sftp://h/a", L"sftp://h/a"));
    wstring zip, inner;
    CHECK(!SplitArchive(L"sftp://h/a.zip/b", zip, inner));
    RemoteAddress a;
    CHECK(ParseRemote(L"ftps://me@h:990/x", a) && a.scheme == L"ftps" && a.user == L"me" && a.host == L"h" && a.port == 990);
    CHECK(ParseRemote(L"sftp://[::1]:2222/", a) && a.host == L"[::1]" && a.port == 2222);
    CHECK(ParseRemote(L"sftp://me@corp.com@h/", a) && a.user == L"me@corp.com" && a.host == L"h");
    for (auto* bad : {L"sftp://-oProxyCommand=calc/", L"sftp://h h/", L"sftp://h:0/", L"sftp://h:99999/", L"sftp://h\"x/", L"sftp://u\"x@h/", L"sftp:///x"})
        CHECK(!ParseRemote(bad, a));
}

static void Names() {
    CHECK(LocalName(L"a.txt") == L"a.txt" && LocalName(L"a:b?.txt") == L"a_b_.txt" && LocalName(L"..\\..\\x") == L".._.._x");
    CHECK(LocalName(L"con") == L"_con" && LocalName(L"COM1.txt") == L"_COM1.txt" && LocalName(L"a. ") == L"a__" && LocalName(L"...") == L"___");
    CHECK(LocalName(L"x:stream") == L"x_stream" && LocalName(wstring(400, L'a') + L".jpg").size() == 200 && LocalName(wstring(400, L'a') + L".jpg").ends_with(L".jpg"));
    CHECK(BadRemoteName("..") && BadRemoteName(".") && BadRemoteName("") && BadRemoteName("a/b") && BadRemoteName("a\nb") && BadRemoteName(string("a\0b", 3)) && !BadRemoteName("a\\b") && !BadRemoteName("..."));
    CHECK(!CheckRemoteName(L"a/b").empty() && !CheckRemoteName(L"..").empty() && CheckRemoteName(L"a:b").empty());
}

static void Parse() {
    FtpLine l;
    SYSTEMTIME now{2026, 3, 0, 10, 12, 0, 0, 0}, t;
    CHECK(ParseMlsd("type=file;size=12;modify=20240131102030;UNIX.mode=0640; a b.txt", l) && l.name == "a b.txt" && l.size == 12 && l.mode == 0640 && !l.dir && FileTimeToSystemTime(&l.mtime, &t) && t.wDay == 31 && t.wSecond == 30);
    CHECK(ParseMlsd("Type=dir;Modify=20240131102030.123; d", l) && l.dir && l.mtime.dwHighDateTime);
    CHECK(!ParseMlsd("type=cdir; .", l) && !ParseMlsd("type=pdir; ..", l) && !ParseMlsd("rubbish", l) && !ParseMlsd("", l));
    CHECK(ParseMlsd("type=OS.unix=slink:/etc; ln", l) && l.link && !l.dir);
    CHECK(ParseList("-rw-r--r--   1 user group   1234 Jan 31 10:20 a  b.txt", now, l) && l.name == "a  b.txt" && l.size == 1234 && l.mode == 0644 && FileTimeToSystemTime(&l.mtime, &t) && t.wYear == 2026 && t.wHour == 10);
    CHECK(ParseList("-rw-r--r-- 1 u g 5 Nov  5 10:20 x", now, l) && FileTimeToSystemTime(&l.mtime, &t) && t.wYear == 2025);  // not in the future
    CHECK(ParseList("drwxr-xr-x 2 u g 4096 Feb 29  2024 dir", now, l) && l.dir && l.name == "dir" && FileTimeToSystemTime(&l.mtime, &t) && t.wYear == 2024 && t.wDay == 29);
    CHECK(ParseList("lrwxrwxrwx 1 u g 7 Jan 1 2024 ln -> target", now, l) && l.link && l.name == "ln");
    CHECK(ParseList("-rw-r--r-- 1 u g 9 2024-01-31 10:20 iso", now, l) && l.name == "iso" && l.size == 9);
    CHECK(ParseList("-rw-r--r--+ 1 u 9 Jan 31 10:20 nogroup", now, l) && l.name == "nogroup");
    CHECK(ParseList("01-31-24  10:20PM       <DIR>          My dir", now, l) && l.dir && l.name == "My dir" && FileTimeToSystemTime(&l.mtime, &t) && t.wHour == 22 && t.wYear == 2024);
    CHECK(ParseList("01-31-2024  12:20AM              5120 a.txt", now, l) && l.size == 5120 && FileTimeToSystemTime(&l.mtime, &t) && t.wHour == 0);
    CHECK(!ParseList("total 12", now, l) && !ParseList("", now, l) && !ParseList("-rw-r--r-- 1 u g", now, l));
    CHECK(PasvPort("227 Entering Passive Mode (10,0,0,1,200,13)") == 200 * 256 + 13 && PasvPort("227 10,0,0,1,1,2") == 258 && !PasvPort("227 (1,2,3)") && !PasvPort("227 (1,2,3,4,999,1)"));
    CHECK(EpsvPort("229 ok (|||51213|)") == 51213 && !EpsvPort("229 ok") && !EpsvPort("229 (|||99999|)") && !EpsvPort("229 (||"));
}

static ListResult List(const wstring& p, wstring* real = nullptr, const std::atomic<bool>* cancel = nullptr) {
    wstring r;
    ListResult l = ListRemote(p, {true, false}, cancel, r);
    if (real) *real = r;
    return l;
}
static const Entry* Find(const ListResult& l, const wchar_t* n) {
    for (auto& e : l.entries) if (e.name == n) return &e;
    return nullptr;
}

// What a user does with files, over whichever protocol.
static void Work(Disk& d, const wstring& base, bool flaky) {
    Hooks h;
    std::vector<DWORD> errors;
    Choice onError = Choice::Skip, onConflict = Choice::Overwrite;
    int conflicts = 0;
    bool canOverwrite = true;
    h.error = [&](const wstring&, DWORD e) { errors.push_back(e); Answer a; a.choice = onError; return a; };
    h.conflict = [&](const Conflict& c) { ++conflicts; canOverwrite = c.canOverwrite; Answer a; a.choice = onConflict; return a; };
    auto fresh = [&] { errors.clear(); conflicts = 0; onError = Choice::Skip; onConflict = Choice::Overwrite; };

    string big = Big(3000000);
    d.dir("/home");
    d.put("/home/a.txt", "hello");
    d.put("/home/big.bin", big);
    d.put("/home/\xED\x95\x9C\xEA\xB8\x80 name.txt", "korean");
    d.dir("/home/sub");
    d.put("/home/sub/x", "x");
    d.put("/home/sub/con", "reserved");
    d.put("/home/sub/a:b", "colon");
    d.put("/home/sub/..\\..\\evil.txt", "evil");
    d.dir("/home/sub/deep");
    d.put("/home/sub/deep/y", "");
    d.link("/home/ln", true);
    d.put("/home/.hidden", "");

    wstring real;
    ListResult l = List(base, &real);
    if (l.error) { printf("%ls: error %lu: %ls\n", base.c_str(), l.error, l.note.c_str()); return; }
    CHECK(!l.error && real == base + L"/home" && l.entries.size() == 6);
    CHECK(Find(l, L"a.txt") && Find(l, L"a.txt")->size == 5 && Find(l, L"a.txt")->mtime.dwHighDateTime && Find(l, L"\uD55C\uAE00 name.txt"));
    CHECK(Find(l, L"sub") && Find(l, L"sub")->isDir() && Find(l, L"ln") && Find(l, L"ln")->isDir() && Find(l, L".hidden")->isHidden());
    CHECK(List(base + L"/nowhere").error);

    const wstring home = base + L"/home";
    // Down
    Wipe(P(L"down"));
    CreateDirectoryW(P(L"down").c_str(), nullptr);
    Progress p;
    OpResult r = Download({home + L"/a.txt", home + L"/big.bin", home + L"/sub", home + L"/\uD55C\uAE00 name.txt", home + L"/ln"}, P(L"down"), h, p);
    CHECK(errors.empty() && !r.cancelled && r.skipped == 1);  // the link
    CHECK(Get(P(L"down\\a.txt")) == "hello" && Get(P(L"down\\big.bin")) == big && Get(P(L"down\\\uD55C\uAE00 name.txt")) == "korean");
    CHECK(Get(P(L"down\\sub\\x")) == "x" && Get(P(L"down\\sub\\_con")) == "reserved" && Get(P(L"down\\sub\\a_b")) == "colon" && Get(P(L"down\\sub\\deep\\y")).empty());
    CHECK(Get(P(L"down\\sub\\.._.._evil.txt")) == "evil" && Get(P(L"evil.txt")) == "<none>" && Get(P(L"..\\evil.txt")) == "<none>");
    CHECK(Names(P(L"down")).size() == 4);
    FileInfo i = Stat(P(L"down\\a.txt"));
    SYSTEMTIME t;
    CHECK(FileTimeToSystemTime(&i.mtime, &t) && t.wYear == 2024 && t.wMonth == 1 && t.wDay == 2);
    CHECK(p.bytes == p.totalBytes && p.items == r.done);
    CHECK(r.undo.steps.size() == 4);

    // Too little room
    testFreeSpace = 6;
    unsigned long long need = 0;
    h.space = [&](const wstring&, unsigned long long n, unsigned long long) { need = n; return Choice::Cancel; };
    Progress tight, tight2;
    r = Download({home + L"/a.txt", home + L"/sub"}, P(L"down2"), h, tight);
    CHECK(r.cancelled && need > 6 && GetFileAttributesW(P(L"down2").c_str()) == INVALID_FILE_ATTRIBUTES);
    testFreeSpace = 4;
    r = Download({home + L"/a.txt"}, P(L"down2"), h, tight2);
    CHECK(r.cancelled && need == 5);
    testFreeSpace = ~0ull;

    // Over files that are there
    fresh();
    Put(P(L"down\\a.txt"), "mine");
    onConflict = Choice::Skip;
    Progress p2;
    r = Download({home + L"/a.txt"}, P(L"down"), h, p2);
    CHECK(conflicts == 1 && r.skipped == 1 && Get(P(L"down\\a.txt")) == "mine");
    onConflict = Choice::KeepBoth;
    Progress p3;
    r = Download({home + L"/a.txt"}, P(L"down"), h, p3);
    CHECK(Get(P(L"down\\a.txt")) == "mine" && Get(P(L"down\\a (2).txt")) == "hello");
    onConflict = Choice::Overwrite;
    Progress p4;
    r = Download({home + L"/a.txt"}, P(L"down"), h, p4);
    CHECK(r.overwritten == 1 && Get(P(L"down\\a.txt")) == "hello" && r.undo.steps.empty());

    // Up
    fresh();
    Wipe(P(L"up"));
    CreateDirectoryW(P(L"up").c_str(), nullptr);
    CreateDirectoryW(P(L"up\\tree").c_str(), nullptr);
    CreateDirectoryW(P(L"up\\tree\\in").c_str(), nullptr);
    CreateDirectoryW(P(L"up\\tree\\empty").c_str(), nullptr);
    Put(P(L"up\\new.bin"), big);
    Put(P(L"up\\zero"), "");
    Put(P(L"up\\tree\\in\\\uD55C.txt"), "deep");
    Progress p5;
    r = Upload({P(L"up\\new.bin"), P(L"up\\zero"), P(L"up\\tree")}, home, h, p5);
    CHECK(errors.empty() && r.skipped == 0 && d.get("/home/new.bin") == big && d.get("/home/zero").empty() && d.get("/home/tree/in/\xED\x95\x9C.txt") == "deep" && d.has("/home/tree/empty"));
    CHECK(d.temps() == 0 && p5.bytes == p5.totalBytes && p5.items == p5.totalItems && r.undo.steps.empty());
    Put(P(L"up\\a.txt"), "newer");
    onConflict = Choice::KeepBoth;
    Progress p6;
    r = Upload({P(L"up\\a.txt")}, home, h, p6);
    CHECK(conflicts == 1 && d.get("/home/a.txt") == "hello" && d.get("/home/a (2).txt") == "newer");
    onConflict = Choice::Overwrite;
    Progress p7;
    r = Upload({P(L"up\\a.txt")}, home, h, p7);
    CHECK(canOverwrite && d.get("/home/a.txt") == "newer" && r.overwritten == 1 && d.temps() == 0);
    Put(P(L"up\\ln"), "file");
    fresh();
    onConflict = Choice::Skip;
    Progress p8;
    r = Upload({P(L"up\\ln")}, home, h, p8);
    CHECK(conflicts == 1 && !canOverwrite && r.skipped == 1);

    // Cancelled on the way: the old file stays, and nothing is left behind.
    if (flaky) {
        fresh();
        string huge = Big(40000000);
        Put(P(L"up\\big.bin"), huge);
        d.put("/home/huge.bin", huge);
        Progress c;
        h.conflict = [&](const Conflict&) { Answer a; a.choice = Choice::Overwrite; return a; };
        std::thread stop([&] { for (int n = 0; c.bytes < 500000 && n < 20000; ++n) Sleep(1); c.cancel = true; });
        r = Upload({P(L"up\\big.bin")}, home, h, c);
        stop.join();
        CHECK(r.cancelled && errors.empty() && d.get("/home/big.bin") == big && d.temps() == 0);
        Progress c2;
        std::thread stop2([&] { for (int n = 0; c2.bytes < 500000 && n < 20000; ++n) Sleep(1); c2.cancel = true; });
        Put(P(L"down\\huge.bin"), "old");
        r = Download({home + L"/huge.bin"}, P(L"down"), h, c2);
        stop2.join();
        CHECK(r.cancelled && Get(P(L"down\\huge.bin")) == "old" && Names(P(L"down")).size() == 6);
        CHECK(!List(home).error);
    }

    // New folder, new name
    fresh();
    Progress q;
    CHECK(RemoteMakeFolder(home, L"made", h, q).done == 1 && d.has("/home/made"));
    CHECK(RemoteMakeFolder(home, L"made", h, q).skipped == 1 && errors.size() == 1);
    CHECK(RemoteRename(home + L"/made", L"Made", h, q).done == 1 && d.has("/home/Made") && !d.has("/home/made"));
    d.put("/home/twin", "small");
    d.put("/home/TWIN", "large");
    r = RemoteRename(home + L"/twin", L"TWIN", h, q);
    CHECK(r.skipped == 1 && !r.note.empty() && d.get("/home/twin") == "small" && d.get("/home/TWIN") == "large");
    r = RemoteRename(home + L"/a.txt", L"new.bin", h, q);
    CHECK(r.skipped == 1 && !r.note.empty() && d.get("/home/new.bin") == big && d.get("/home/a.txt") == "newer");
    CHECK(RemoteRename(home + L"/zero", L"null", h, q).done == 1 && d.has("/home/null"));
    // A line break would begin another command.
    d.put("/home/victim", "");
    fresh();
    if (base.rfind(L"ftp", 0) == 0) {
        RemoteRename(home + L"/null", L"x\r\nDELE /home/victim", h, q);
        CHECK(d.has("/home/victim") && errors.size() == 1);
    }

    // For viewing
    fresh();
    wstring file;
    Progress v;
    DownloadTemp(home + L"/a.txt", P(L"view"), file, h, v);
    CHECK(file == P(L"view\\a.txt") && Get(file) == "newer" && Get(file + L":Zone.Identifier").find("ZoneId=3") != string::npos);

    // Gone for good, but not what a link leads to
    fresh();
    Progress w;
    r = RemoteDelete({home + L"/sub", home + L"/ln", home + L"/new.bin"}, h, w);
    CHECK(errors.empty() && !r.cancelled && !d.has("/home/sub") && !d.has("/home/sub/deep/y") && !d.has("/home/ln") && !d.has("/home/new.bin") && d.has("/home/tree/in"));
    CHECK(r.undo.steps.empty() && w.items == w.totalItems);
    r = RemoteDelete({home + L"/nowhere"}, h, w);
    CHECK(errors.size() == 1 && r.skipped == 1);
}

static void FtpTests(PCCERT_CONTEXT cert, PCCERT_CONTEXT other) {
    Hooks h;
    std::vector<DWORD> errors;
    std::vector<wstring> why;
    Choice onError = Choice::Skip;
    h.error = [&](const wstring&, DWORD e) { errors.push_back(e); why.push_back(h.why); Answer a; a.choice = onError; return a; };
    h.conflict = [](const Conflict&) { Answer a; a.choice = Choice::Overwrite; return a; };
    auto base = [](const wchar_t* s, const wstring& host) { return s + (L"://me@" + host); };

    {  // plain
        Ftp& f = *new Ftp;  // the threads of the servers live until the end
        wstring b = base(L"ftp", f.start());
        asked = {};
        asked.plainOk = false;
        CHECK(List(b).error == ERROR_CANCELLED && asked.plain == 1 && f.logins == 0);  // nothing was sent
        asked.plainOk = true;
        Work(f.disk, b, true);
        CHECK(asked.password == 1 && asked.plain == 2 && f.clearPass == f.logins);
    }
    {  // without the newer commands, and no name can be taken that is in use
        Ftp& f = *new Ftp;
        f.mlsd = f.listDashA = false;
        f.strictRename = true;
        Work(f.disk, base(L"ftp", f.start()), false);
    }
    {  // encrypted
        Ftp& f = *new Ftp;
        f.cert = cert;
        wstring b = base(L"ftps", f.start());
        asked = {};
        asked.trust = false;
        ListResult l = List(b);
        CHECK(l.error == ERR_REMOTE_TRUST && !l.note.empty() && asked.cert == 1 && asked.print.size() == 64 && f.logins == 0);
        asked.trust = true;
        Work(f.disk, b, true);
        CHECK(asked.cert == 2 && f.clearPass == 0 && GetRemoteServer(b).certificate == asked.print);  // accepted once, remembered
        RemoteDisconnect(b);
        CHECK(!List(b).error && asked.cert == 2 && asked.password == 2);
    }
    {  // another certificate than the accepted one
        Ftp& f = *new Ftp;
        f.cert = other;
        wstring b = base(L"ftps", f.start());
        RemoteServer s;
        s.url = b;
        s.certificate = wstring(64, L'0');
        SetRemoteServer(s);
        asked = {};
        asked.trust = false;
        CHECK(List(b).error == ERR_REMOTE_TRUST && asked.cert == 1 && f.logins == 0);
    }
    {  // the files come from someone else than the folder
        Ftp& f = *new Ftp;
        f.cert = cert;
        f.dataCert = other;
        f.disk.dir("/home");
        wstring b = base(L"ftps", f.start());
        asked = {};
        CHECK(List(b).error == ERR_REMOTE_TRUST);
    }
    {  // no encryption although it was asked for: never on without
        Ftp& f = *new Ftp;
        asked = {};
        ListResult l = List(base(L"ftps", f.start()));
        CHECK(l.error == ERR_REMOTE_TRUST && f.logins == 0 && !f.said("USER") && !f.said("PASS"));
    }
    {  // an answer slipped in before the encryption began
        Ftp& f = *new Ftp;
        f.cert = cert;
        f.inject = true;
        asked = {};
        CHECK(List(base(L"ftps", f.start())).error == ERR_REMOTE_PROTOCOL && f.logins == 0);
    }
    {  // wrong passwords, never repeated to the user
        Ftp& f = *new Ftp;
        f.disk.dir("/home");
        wstring b = base(L"ftp", f.start());
        asked = {};
        asked.answer = L"nonsense";
        ListResult l = List(b);
        CHECK(l.error == ERR_REMOTE_LOGIN && asked.password == 4 && asked.wrong == 3 && l.note.find(L"nonsense") == wstring::npos && l.note.find(L"secret") == wstring::npos);
        asked.answer = L"secret";
        CHECK(!List(b).error || !List(b).error);
        SetRemotePassword(b, L"secret", false);
        CHECK(!List(b).error && !HasSavedPassword(b));
    }
    {  // saved passwords, in the Credential Manager: the address is one of this run only, and all is removed again
        Ftp& f = *new Ftp;
        f.disk.dir("/home");
        wstring b = base(L"ftp", f.start());
        CHECK(!HasSavedPassword(b));
        SetRemotePassword(b, L"secret", true);
        CHECK(!HasSavedPassword(b));  // not before the server has accepted it
        CHECK(!List(b).error && HasSavedPassword(b));
        DeleteSavedPassword(b);
        CHECK(!HasSavedPassword(b));
        RemoteDisconnect(b);
        // Deleted before the server has accepted it: it must not be written afterwards.
        SetRemotePassword(b, L"secret", true);
        DeleteSavedPassword(b);
        CHECK(!List(b).error && !HasSavedPassword(b));
        DeleteSavedPassword(b);
        RemoteDisconnect(b);
    }
    {  // the accepted keys of SSH servers
        wstring before = KnownHostsFile();
        SetKnownHostsFile(P(L"known"));
        Put(P(L"known"), "host ssh-ed25519 AAAA\n");
        Put(P(L"known.other"), "stays");
        DeleteKnownHosts();
        CHECK(GetFileAttributesW(P(L"known").c_str()) == INVALID_FILE_ATTRIBUTES && Get(P(L"known.other")) == "stays");
        DeleteKnownHosts();  // nothing there: no harm
        SetKnownHostsFile(before);
    }
    {  // broken connections
        Ftp& f = *new Ftp;
        wstring b = base(L"ftp", f.start()), home = b + L"/home";
        asked = {};
        string big = Big(2000000);
        f.disk.dir("/home");
        f.disk.put("/home/big.bin", big);
        Wipe(P(L"cut"));
        CreateDirectoryW(P(L"cut").c_str(), nullptr);
        Put(P(L"cut\\big.bin"), "old");
        CHECK(!List(home).error);
        f.cutAfter = 300000;
        errors.clear();
        Progress p;
        OpResult r = Download({home + L"/big.bin"}, P(L"cut"), h, p);
        CHECK(errors.size() == 1 && r.skipped == 1 && Get(P(L"cut\\big.bin")) == "old" && Names(P(L"cut")).size() == 1);
        // Once more, as the user would choose it: a new connection is made by itself.
        errors.clear();
        onError = Choice::Retry;
        f.cutAfter = 300000;
        Progress p2;
        r = Download({home + L"/big.bin"}, P(L"cut"), h, p2);
        CHECK(errors.size() == 1 && r.done == 1 && Get(P(L"cut\\big.bin")) == big && Names(P(L"cut")).size() == 1 && p2.bytes == p2.totalBytes);
        // A server that says it was all, but it was not.
        onError = Choice::Skip;
        errors.clear();
        f.shortFile = true;
        Put(P(L"cut\\big.bin"), "old");
        Progress p3;
        Download({home + L"/big.bin"}, P(L"cut"), h, p3);
        CHECK(errors.size() == 1 && Get(P(L"cut\\big.bin")) == "old" && Names(P(L"cut")).size() == 1);
        f.shortFile = false;
        // Up: the old file stays, and the unfinished one is removed over a new connection.
        errors.clear();
        Put(P(L"cut\\big.bin"), big + "longer");
        f.cutAfter = 300000;
        Progress p4;
        r = Upload({P(L"cut\\big.bin")}, home, h, p4);
        CHECK(errors.size() == 1 && r.skipped == 1 && f.disk.get("/home/big.bin") == big && f.disk.temps() == 0);
        errors.clear();
        f.loseBytes = true;
        Progress p5;
        Upload({P(L"cut\\big.bin")}, home, h, p5);
        CHECK(errors.size() == 1 && !why.back().empty() && f.disk.get("/home/big.bin") == big && f.disk.temps() == 0);
        f.loseBytes = false;
        // A crawling server: the cancel does not wait for it.
        f.slow = true;
        std::atomic<bool> stop{false};
        Progress p6;
        std::thread t([&] { Sleep(500); p6.cancel = true; });
        ULONGLONG at = GetTickCount64();
        r = Download({home + L"/big.bin"}, P(L"cut"), h, p6);
        t.join();
        CHECK(r.cancelled && GetTickCount64() - at < 7000);
        f.slow = false;
        // One that says nothing any more.
        f.stall = true;
        std::thread t2([&] { Sleep(300); stop = true; });
        at = GetTickCount64();
        CHECK(List(home, nullptr, &stop).error == ERROR_CANCELLED && GetTickCount64() - at < 2000);
        t2.join();
        f.stall = false;
    }
    {  // nobody there
        int port;
        SOCKET s = Ftp::listenOn(port);
        closesocket(s);
        asked = {};
        ListResult l = List(L"ftp://me@127.0.0.1:" + std::to_wstring(port) + L"/");
        CHECK(l.error && !l.note.empty());
    }
    {  // without a name: anonymous, and nothing is asked for
        Ftp& f = *new Ftp;
        f.pass = "anonymous@";
        f.disk.dir("/home");
        asked = {};
        CHECK(!List(L"ftp://" + f.start()).error && asked.password == 0 && f.said("USER anonymous"));
    }
}

static void SftpTests() {
    auto start = [](Sftp*& s, Disk& d, Status& st) {
        auto l = std::make_unique<Sftp>(d);
        s = l.get();
        return StartSftp(std::move(l), nullptr, 1000, st);
    };
    for (size_t most : {(size_t)1 << 20, (size_t)5000}) {  // the second gives less than was asked for
        Disk d;
        Sftp* s;
        Status st;
        string big = Big(1000000), got;
        auto f = start(s, d, st);
        s->most = most;
        CHECK(!st);
        d.dir("/home");
        d.put("/home/big", big);
        d.link("/home/ln", true);
        d.link("/home/gone", false);
        d.put("/home/a\nb", "");
        std::vector<RemoteEntry> v;
        CHECK(!f->List("/home", v) && v.size() == 3);  // the name with a line break is left out
        for (auto& e : v) if (e.name == L"ln") CHECK(e.link && e.isDir());
        CHECK(!f->Get("/home/big", [&](const char* p, size_t n) -> DWORD { got.append(p, n); return 0; }) && got == big && s->open.empty());
        size_t at = 0;
        CHECK(!f->Put("/home/up", [&](char* p, size_t n, size_t& g) -> DWORD { g = std::min(n, big.size() - at); memcpy(p, big.data() + at, g); at += g; return 0; }) && d.get("/home/up") == big);
        CHECK(f->Put("/home/up", [](char*, size_t, size_t& g) -> DWORD { g = 0; return 0; }).code && d.get("/home/up") == big);  // never over a file
        CHECK(f->Get("/home/none", [](const char*, size_t) -> DWORD { return 0; }).code == ERROR_FILE_NOT_FOUND);
        bool yes = false;
        CHECK(!f->Exists("/home/up", yes) && yes && !f->Exists("/home/no", yes) && !yes);
        d.put("/home/old", "old");
        CHECK(f->Rename("/home/up", "/home/old", false).code && d.get("/home/old") == "old" && !f->Rename("/home/up", "/home/old", true) && d.get("/home/old") == big);
        // Stopped in the middle, the connection is still good.
        int parts = 0;
        CHECK(f->Get("/home/big", [&](const char*, size_t) -> DWORD { return ++parts > 3 ? ERROR_CANCELLED : 0; }).code == ERROR_CANCELLED && !f->broken && s->open.empty());
        CHECK(!f->Ping());
    }
    for (bool posix : {true, false}) {  // the whole way, with and without the renaming that replaces
        static Disk d[2];
        Disk& disk = d[posix];
        testSftpLink = [&disk, posix] { auto l = std::make_unique<Sftp>(disk); l->posix = posix; return l; };
        Work(disk, posix ? L"sftp://me@one.test" : L"sftp://me@two.test", true);
        testSftpLink = nullptr;
    }
    {  // the connection breaks
        Disk d;
        Sftp* s;
        Status st;
        auto f = start(s, d, st);
        d.put("/big", Big(1000000));
        s->cutAfter = 300000;
        size_t n = 0;
        CHECK(f->Get("/big", [&](const char*, size_t k) -> DWORD { n += k; return 0; }).code == ERROR_NETNAME_DELETED && f->broken && n <= 300000 + 32768);
    }
    {  // silence
        Disk d;
        Sftp* s;
        Status st;
        auto f = start(s, d, st);
        s->stall = true;
        std::atomic<bool> stop{true};
        f->cancel = &stop;
        CHECK(f->Ping().code == ERROR_CANCELLED && f->broken);
    }
    // Answers made to do harm: lengths that lie, unknown numbers, nothing at all.
    for (auto& e : {string("\xff\xff\xff\xff", 4), string("\0\0\0\0", 4), string("\0\0\0\x01\x68", 5), string("\0\0\0\x09\x68\0\0\0\x02\xff\xff\xff\xff", 13), string("\0\0\0\x05\x65\0\0\0\x63", 9),
                    string("\0\0\0\x0d\x68\0\0\0\x01\xff\xff\xff\xff\xff\xff\xff\xff", 17)}) {
        Disk d;
        Sftp* s;
        Status st;
        auto f = start(s, d, st);
        s->evil = e;
        std::vector<RemoteEntry> v;
        CHECK(f->List("/", v).code == ERR_REMOTE_PROTOCOL || f->broken);
    }
    {  // a program that is no server
        Status st;
        wchar_t sys[MAX_PATH];
        GetSystemDirectoryW(sys, MAX_PATH);
        auto l = RunSftp(L"\"" + wstring(sys) + L"\\cmd.exe\" /c echo hello", st);
        CHECK(!st);
        auto f = StartSftp(std::move(l), nullptr, 5000, st);
        CHECK(st.code);
    }
}

// The server of OpenSSH itself, when Git for Windows brought it along.
static void RealSftp() {
    wstring exe = L"C:\\Program Files\\Git\\usr\\lib\\ssh\\sftp-server.exe";
    if (!Stat(exe).exists()) { printf("no sftp-server.exe here, left out\n"); return; }
    wchar_t path[8192] = L"";  // its DLLs are elsewhere
    GetEnvironmentVariableW(L"PATH", path, 8192);
    SetEnvironmentVariableW(L"PATH", (wstring(path) + L";C:\\Program Files\\Git\\usr\\bin").c_str());
    CreateDirectoryW(P(L"real").c_str(), nullptr);
    Status st;
    auto l = RunSftp(L"\"" + exe + L"\"", st);
    CHECK(!st);
    auto f = StartSftp(std::move(l), nullptr, 10000, st);
    CHECK(!st);
    if (st) return;
    string dir = ToUtf8(P(L"real")), big = Big(5000000), got;
    for (auto& c : dir) if (c == '\\') c = '/';
    dir = "/" + string(1, (char)tolower(dir[0])) + dir.substr(2);
    size_t at = 0;
    st = f->Put(dir + "/big", [&](char* p, size_t n, size_t& g) -> DWORD { g = std::min(n, big.size() - at); memcpy(p, big.data() + at, g); at += g; return 0; });
    CHECK(!st && Get(P(L"real\\big")) == big);
    CHECK(!f->Get(dir + "/big", [&](const char* p, size_t n) -> DWORD { got.append(p, n); return 0; }) && got == big);
    FILETIME t = FromUnix(1700000000);
    f->SetMeta(dir + "/big", &t, -1);
    std::vector<RemoteEntry> v;
    CHECK(!f->MakeDir(dir + "/d") && !f->List(dir, v) && v.size() == 2);
    for (auto& e : v) if (e.name == L"big") CHECK(e.size == big.size() && CompareFileTime(&e.mtime, &t) == 0);
    Put(P(L"real\\old"), "old");
    CHECK(f->Rename(dir + "/big", dir + "/old", false).code && Get(P(L"real\\old")) == "old" && !f->Rename(dir + "/big", dir + "/old", true) && Get(P(L"real\\old")) == big);
    CHECK(!f->RemoveFile(dir + "/old") && !f->RemoveDir(dir + "/d") && f->RemoveFile(dir + "/old").code == ERROR_FILE_NOT_FOUND);
}

int wmain() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    GetLongPathNameW(tmp, tmp, MAX_PATH);
    root = wstring(tmp) + L"hdir-remote-test-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(root.c_str(), nullptr);
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    SetRemoteAsker([](RemoteAsk& a) {
        if (a.kind == RemoteAsk::Password) { ++asked.password; asked.wrong += a.wrong; a.answer = asked.answer; a.ok = true; }
        if (a.kind == RemoteAsk::Certificate) { ++asked.cert; asked.print = a.print; asked.text = a.text; a.ok = asked.trust; }
        if (a.kind == RemoteAsk::Plain) { ++asked.plain; a.ok = asked.plainOk; }
    });
    Paths();
    Names();
    Parse();
    FtpTests(MakeCert(L"HDir-test-key-1"), MakeCert(L"HDir-test-key-2"));
    SftpTests();
    RealSftp();
    DropKey(L"HDir-test-key-1");
    DropKey(L"HDir-test-key-2");
    Wipe(root);
    printf("%d checks, %d failed\n", checks, fails);
    fflush(stdout);
    ExitProcess(fails != 0);  // the servers still wait for connections
}
