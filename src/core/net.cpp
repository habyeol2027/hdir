#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>

#include "core/net.h"

#define SECURITY_WIN32
#define SCHANNEL_USE_BLACKLISTS
#include <subauth.h>
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>

#include <algorithm>
#include <cstring>
#include <thread>

#include "core/i18n.h"

namespace core {

namespace {

// The DLLs are loaded with the first connection, so that the program starts as fast as before.
struct Api {
#define F(f) decltype(&::f) f = nullptr;
    F(WSAStartup) F(WSAGetLastError) F(WSAPoll) F(WSAIoctl) F(socket) F(closesocket) F(connect) F(send) F(recv)
    F(shutdown) F(ioctlsocket) F(getpeername) F(setsockopt) F(getsockopt) F(GetAddrInfoW) F(FreeAddrInfoW)
    F(CertGetCertificateChain) F(CertFreeCertificateChain) F(CertVerifyCertificateChainPolicy) F(CertFreeCertificateContext) F(CertGetNameStringW)
#undef F
    PSecurityFunctionTableW sec = nullptr;
    bool ok = false;
};
HMODULE System(const wchar_t* name) { return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); }

const Api& Net() {
    static const Api api = [] {
        Api a;
        HMODULE ws = System(L"ws2_32.dll"), crypt = System(L"crypt32.dll"), sec = System(L"secur32.dll");
        bool ok = ws && crypt && sec;
#define F(m, f) ok = ok && (a.f = (decltype(a.f))(void*)GetProcAddress(m, #f)) != nullptr;
        F(ws, WSAStartup) F(ws, WSAGetLastError) F(ws, WSAPoll) F(ws, WSAIoctl) F(ws, socket) F(ws, closesocket) F(ws, connect) F(ws, send) F(ws, recv)
        F(ws, shutdown) F(ws, ioctlsocket) F(ws, getpeername) F(ws, setsockopt) F(ws, getsockopt) F(ws, GetAddrInfoW) F(ws, FreeAddrInfoW)
        F(crypt, CertGetCertificateChain) F(crypt, CertFreeCertificateChain) F(crypt, CertVerifyCertificateChainPolicy)
        F(crypt, CertFreeCertificateContext) F(crypt, CertGetNameStringW)
#undef F
        if (!ok) return a;
        auto init = (INIT_SECURITY_INTERFACE_W)(void*)GetProcAddress(sec, "InitSecurityInterfaceW");
        a.sec = init ? init() : nullptr;
        WSADATA d;
        a.ok = a.sec && !a.WSAStartup(MAKEWORD(2, 2), &d);
        return a;
    }();
    return api;
}

std::string Sha256(const std::string& data) {
    unsigned char h[32]{};
    BCRYPT_ALG_HANDLE a = nullptr;
    BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    BCryptHash(a, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), h, 32);
    BCryptCloseAlgorithmProvider(a, 0);
    std::string s;
    for (unsigned char c : h) { s += "0123456789abcdef"[c >> 4]; s += "0123456789abcdef"[c & 15]; }
    return s;
}

// "": the certificate belongs to the host and comes from someone Windows trusts.
std::wstring CertificateProblem(PCCERT_CONTEXT cert, const std::wstring& host) {
    const Api& n = Net();
    char server[] = szOID_PKIX_KP_SERVER_AUTH;
    char* usage[] = {server};
    CERT_CHAIN_PARA cp{};
    cp.cbSize = sizeof cp;
    cp.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    cp.RequestedUsage.Usage.cUsageIdentifier = 1;
    cp.RequestedUsage.Usage.rgpszUsageIdentifier = usage;
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    if (!n.CertGetCertificateChain(nullptr, cert, nullptr, cert->hCertStore, &cp, 0, nullptr, &chain)) return Tr(L"The certificate could not be checked.");
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl{};
    ssl.cbSize = sizeof ssl;
    ssl.dwAuthType = AUTHTYPE_SERVER;
    ssl.pwszServerName = const_cast<wchar_t*>(host.c_str());
    CERT_CHAIN_POLICY_PARA pp{};
    pp.cbSize = sizeof pp;
    pp.pvExtraPolicyPara = &ssl;
    CERT_CHAIN_POLICY_STATUS ps{};
    ps.cbSize = sizeof ps;
    BOOL ok = n.CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &pp, &ps);
    n.CertFreeCertificateChain(chain);
    if (!ok) return Tr(L"The certificate could not be checked.");
    switch (ps.dwError) {
        case 0: return L"";
        case (DWORD)CERT_E_CN_NO_MATCH: return Tr(L"The certificate belongs to another server.");
        case (DWORD)CERT_E_EXPIRED: return Tr(L"The certificate has expired or is not valid yet.");
        case (DWORD)CERT_E_UNTRUSTEDROOT:
        case (DWORD)CERT_E_CHAINING: return Tr(L"Nobody that Windows trusts has confirmed the certificate. The server may have made it itself.");
        case (DWORD)CRYPT_E_REVOKED: return Tr(L"The certificate was revoked.");
    }
    wchar_t code[16];
    swprintf(code, 16, L"0x%08lX", ps.dwError);
    return Tr(L"The certificate is not valid ({0}).", code);
}

Status TlsProblem(SECURITY_STATUS s) {
    wchar_t code[16];
    swprintf(code, 16, L"0x%08lX", (unsigned long)s);
    return {ERR_REMOTE_PROTOCOL, Tr(L"The encrypted connection could not be made ({0}).", code)};
}
Status Lost() { return {ERROR_NETNAME_DELETED, Tr(L"The connection to the server was lost.")}; }
Status Silent() { return {ERROR_SEM_TIMEOUT, Tr(L"The server does not respond.")}; }
Status Nonsense() { return {ERR_REMOTE_PROTOCOL, Tr(L"The server sent an answer that makes no sense.")}; }

}  // namespace

// ---- TLS ----

Status TlsClient::Open() {
    if (cred_) return {};
    if (!Net().ok) return {ERROR_PROC_NOT_FOUND, L""};
    auto* c = new CredHandle{};
    TLS_PARAMETERS tls{};
    tls.grbitDisabledProtocols = (DWORD) ~(SP_PROT_TLS1_2_CLIENT | SP_PROT_TLS1_3_CLIENT);
    SCH_CREDENTIALS sc{};
    sc.dwVersion = SCH_CREDENTIALS_VERSION;
    sc.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
    sc.cTlsParameters = 1;
    sc.pTlsParameters = &tls;
    TimeStamp ts;
    auto acquire = [&](void* data) {
        return Net().sec->AcquireCredentialsHandleW(nullptr, const_cast<wchar_t*>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND, nullptr, data, nullptr, nullptr, c, &ts);
    };
    SECURITY_STATUS s = acquire(&sc);
    if (s != SEC_E_OK) {  // Windows 10 before version 1809
        SCHANNEL_CRED old{};
        old.dwVersion = SCHANNEL_CRED_VERSION;
        old.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
        old.dwFlags = sc.dwFlags;
        s = acquire(&old);
    }
    if (s != SEC_E_OK) {
        delete c;
        return TlsProblem(s);
    }
    cred_ = c;
    return {};
}
TlsClient::~TlsClient() {
    if (!cred_) return;
    Net().sec->FreeCredentialsHandle((CredHandle*)cred_);
    delete (CredHandle*)cred_;
}

// ---- Connection ----

struct NetStream::State {
    SOCKET s = INVALID_SOCKET;
    bool tls = false, closed = false, context = false;
    CtxtHandle ctx{};
    SecPkgContext_StreamSizes sizes{};
    TlsClient* client = nullptr;
    std::string in;     // as it came from the network
    std::string plain;  // decrypted
    size_t at = 0;      // in plain
};

NetStream::NetStream() : s_(new State) {}
NetStream::~NetStream() { Close(); }

void NetStream::Close() {
    if (s_->context) Net().sec->DeleteSecurityContext(&s_->ctx);
    if (s_->s != INVALID_SOCKET) Net().closesocket(s_->s);
    *s_ = State{};
}
bool NetStream::Pending() const { return s_->at < s_->plain.size() || !s_->in.empty(); }

// Waits until the socket can be read or written.
static Status Wait(SOCKET s, short events, int timeout, const std::atomic<bool>* cancel) {
    ULONGLONG until = GetTickCount64() + (ULONGLONG)timeout;
    for (;;) {
        if (cancel && *cancel) return {ERROR_CANCELLED, L""};
        WSAPOLLFD p{s, events, 0};
        int n = Net().WSAPoll(&p, 1, 100);
        if (n < 0) return Lost();
        if (n > 0) return {};
        if (GetTickCount64() > until) return Silent();
    }
}

static Status Dial(const sockaddr* a, int len, int timeout, const std::atomic<bool>* cancel, SOCKET& out) {
    const Api& n = Net();
    SOCKET s = n.socket(a->sa_family, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return {(DWORD)n.WSAGetLastError(), L""};
    u_long on = 1;
    n.ioctlsocket(s, (long)FIONBIO, &on);
    n.connect(s, a, len);
    ULONGLONG until = GetTickCount64() + (ULONGLONG)timeout;
    Status st;
    for (;;) {
        if (cancel && *cancel) { st = {ERROR_CANCELLED, L""}; break; }
        WSAPOLLFD p{s, POLLOUT, 0};
        int r = n.WSAPoll(&p, 1, 100);
        int err = 0, size = sizeof err;
        n.getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&err, &size);
        if (err || (r > 0 && (p.revents & (POLLERR | POLLHUP)))) {
            st = {(DWORD)(err ? err : WSAECONNREFUSED), L""};
            if (!err || err == WSAECONNREFUSED) st.text = Tr(L"The server refused the connection. Check the address and the port.");
            else if (err == WSAETIMEDOUT) st = Silent();
            break;
        }
        if (r > 0 && (p.revents & POLLOUT)) break;
        if (GetTickCount64() > until) { st = Silent(); break; }
    }
    if (st) {
        n.closesocket(s);
        return st;
    }
    int yes = 1;
    n.setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&yes, sizeof yes);
    tcp_keepalive ka{1, 30000, 5000};  // the control connection is silent during a long transfer
    DWORD done;
    n.WSAIoctl(s, SIO_KEEPALIVE_VALS, &ka, sizeof ka, nullptr, 0, &done, nullptr, nullptr);
    out = s;
    return {};
}

Status NetStream::Connect(const std::wstring& host, int port) {
    if (!Net().ok) return {ERROR_PROC_NOT_FOUND, L""};
    // The search for the address cannot be stopped, so after a cancel it is left to end by itself.
    struct Lookup {
        std::wstring host, port;
        ADDRINFOW* found = nullptr;
        int err = 0;
        std::atomic<bool> done{false};
        ~Lookup() { if (found) Net().FreeAddrInfoW(found); }
    };
    auto l = std::make_shared<Lookup>();
    l->host = host.size() > 2 && host[0] == L'[' ? host.substr(1, host.size() - 2) : host;
    l->port = std::to_wstring(port);
    std::thread([l] {
        ADDRINFOW hint{};
        hint.ai_socktype = SOCK_STREAM;
        l->err = Net().GetAddrInfoW(l->host.c_str(), l->port.c_str(), &hint, &l->found);
        l->done = true;
    }).detach();
    for (ULONGLONG until = GetTickCount64() + (ULONGLONG)timeout; !l->done; Sleep(5)) {
        if (cancel && *cancel) return {ERROR_CANCELLED, L""};
        if (GetTickCount64() > until) return Silent();
    }
    if (l->err || !l->found) return {(DWORD)(l->err ? l->err : WSAHOST_NOT_FOUND), Tr(L"The server was not found: {0}", host)};
    Status st;
    for (auto* a = l->found; a; a = a->ai_next) {
        st = Dial(a->ai_addr, (int)a->ai_addrlen, std::min(timeout, 15000), cancel, s_->s);
        if (!st || st.code == ERROR_CANCELLED) break;
    }
    return st;
}

Status NetStream::ConnectSame(const NetStream& o, int port) {
    sockaddr_storage a{};
    int len = sizeof a;
    if (o.s_->s == INVALID_SOCKET || Net().getpeername(o.s_->s, (sockaddr*)&a, &len)) return Lost();
    u_short p = (u_short)((port & 255) << 8 | port >> 8);
    if (a.ss_family == AF_INET6) ((sockaddr_in6*)&a)->sin6_port = p;
    else ((sockaddr_in*)&a)->sin_port = p;
    return Dial((sockaddr*)&a, len, std::min(timeout, 15000), cancel, s_->s);
}
bool NetStream::v6() const {
    sockaddr_storage a{};
    int len = sizeof a;
    return s_->s != INVALID_SOCKET && !Net().getpeername(s_->s, (sockaddr*)&a, &len) && a.ss_family == AF_INET6;
}

static Status RawWrite(SOCKET s, const char* p, size_t n, int timeout, const std::atomic<bool>* cancel) {
    while (n) {
        if (cancel && *cancel) return {ERROR_CANCELLED, L""};
        int k = Net().send(s, p, (int)std::min<size_t>(n, 1 << 20), 0);
        if (k > 0) { p += k; n -= (size_t)k; continue; }
        if (Net().WSAGetLastError() != WSAEWOULDBLOCK) return Lost();
        if (Status st = Wait(s, POLLOUT, timeout, cancel)) return st;
    }
    return {};
}
// got 0: closed
static Status RawRead(SOCKET s, std::string& to, size_t& got, int timeout, const std::atomic<bool>* cancel) {
    char b[65536];
    for (;;) {
        if (cancel && *cancel) return {ERROR_CANCELLED, L""};
        int k = Net().recv(s, b, sizeof b, 0);
        if (k >= 0) { to.append(b, (size_t)k); got = (size_t)k; return {}; }
        if (Net().WSAGetLastError() != WSAEWOULDBLOCK) return Lost();
        if (Status st = Wait(s, POLLIN, timeout, cancel)) return st;
    }
}

// later: goes on with a message that TLS 1.3 sends after the handshake. It is in `in` already.
static Status Handshake(const NetStream& io, SOCKET s, const std::wstring& host, void* cred, CtxtHandle& ctx, bool& has, std::string& in, bool later) {
    const Api& n = Net();
    const ULONG req = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM |
                      ISC_REQ_MANUAL_CRED_VALIDATION | ISC_REQ_USE_SUPPLIED_CREDS;
    bool first = !later, read = false;
    for (;;) {
        if (read || (!first && in.empty())) {
            size_t got = 0;
            if (Status st = RawRead(s, in, got, io.timeout, io.cancel)) return st;
            if (!got) return Lost();
            if (in.size() > 1 << 20) return Nonsense();
        }
        SecBuffer ib[2] = {{(ULONG)in.size(), SECBUFFER_TOKEN, in.data()}, {0, SECBUFFER_EMPTY, nullptr}}, ob[1] = {{0, SECBUFFER_TOKEN, nullptr}};
        SecBufferDesc id{SECBUFFER_VERSION, 2, ib}, od{SECBUFFER_VERSION, 1, ob};
        ULONG attr = 0;
        TimeStamp ts;
        SECURITY_STATUS r = n.sec->InitializeSecurityContextW((CredHandle*)cred, has ? &ctx : nullptr, const_cast<wchar_t*>(host.c_str()), req, 0, 0,
                                                              first ? nullptr : &id, 0, &ctx, &od, &attr, &ts);
        read = r == SEC_E_INCOMPLETE_MESSAGE;
        if (read) continue;
        bool good = r == SEC_E_OK || r == SEC_I_CONTINUE_NEEDED || r == SEC_I_INCOMPLETE_CREDENTIALS;
        if (good) has = true;
        Status sent;
        if (ob[0].pvBuffer) {
            if (ob[0].cbBuffer) sent = RawWrite(s, (const char*)ob[0].pvBuffer, ob[0].cbBuffer, io.timeout, io.cancel);
            n.sec->FreeContextBuffer(ob[0].pvBuffer);
        }
        if (sent) return sent;
        if (!good) return TlsProblem(r);
        // Incomplete credentials: the server would like a certificate of ours. Once more, it goes on without.
        if (!first && r != SEC_I_INCOMPLETE_CREDENTIALS) {
            if (ib[1].BufferType == SECBUFFER_EXTRA && ib[1].cbBuffer) in.erase(0, in.size() - ib[1].cbBuffer);
            else in.clear();
        }
        first = false;
        if (r == SEC_E_OK) return {};
    }
}

Status NetStream::StartTls(TlsClient& t) {
    const Api& n = Net();
    if (Pending()) return Nonsense();  // put in before the encryption began
    if (Status st = t.Open()) return st;
    s_->client = &t;
    if (Status st = Handshake(*this, s_->s, t.host, t.cred_, s_->ctx, s_->context, s_->in, false)) return st;
    if (n.sec->QueryContextAttributesW(&s_->ctx, SECPKG_ATTR_STREAM_SIZES, &s_->sizes) != SEC_E_OK) return TlsProblem(SEC_E_INTERNAL_ERROR);
    PCCERT_CONTEXT cert = nullptr;
    if (n.sec->QueryContextAttributesW(&s_->ctx, SECPKG_ATTR_REMOTE_CERT_CONTEXT, (void*)&cert) != SEC_E_OK || !cert) return TlsProblem(SEC_E_CERT_UNKNOWN);
    std::string raw((const char*)cert->pbCertEncoded, cert->cbCertEncoded);
    Status st;
    if (t.certificate.empty()) {
        std::wstring why = CertificateProblem(cert, t.host);
        if (!why.empty()) {
            wchar_t name[256] = L"";
            n.CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
            for (auto& c : name) if (c && c < 32) c = L' ';
            if (!t.ask || !t.ask(why + L"\n" + Tr(L"Issued to: {0}", name), FromUtf8(Sha256(raw)))) st = {ERR_REMOTE_TRUST, why};
        }
        if (!st) t.certificate = raw;
    } else if (t.certificate != raw) {
        st = {ERR_REMOTE_TRUST, Tr(L"The server showed another certificate for the transfer.")};
    }
    n.CertFreeCertificateContext(cert);
    s_->tls = !st;
    return st;
}

Status NetStream::Read(char* to, size_t size, size_t& got) {
    State& s = *s_;
    got = 0;
    if (s.s == INVALID_SOCKET) return Lost();
    for (;;) {
        if (s.at < s.plain.size()) {
            got = std::min(size, s.plain.size() - s.at);
            memcpy(to, s.plain.data() + s.at, got);
            s.at += got;
            if (s.at == s.plain.size()) { s.plain.clear(); s.at = 0; }
            return {};
        }
        if (s.closed) return {};
        size_t n = 0;
        if (!s.tls) {
            if (Status st = RawRead(s.s, s.plain, n, timeout, cancel)) return st;
            if (!n) s.closed = true;
            continue;
        }
        SECURITY_STATUS r = SEC_E_INCOMPLETE_MESSAGE;
        SecBuffer b[4]{};
        if (!s.in.empty()) {
            b[0] = {(ULONG)s.in.size(), SECBUFFER_DATA, s.in.data()};
            SecBufferDesc d{SECBUFFER_VERSION, 4, b};
            r = Net().sec->DecryptMessage(&s.ctx, &d, 0, nullptr);
        }
        if (r == SEC_E_INCOMPLETE_MESSAGE) {
            if (Status st = RawRead(s.s, s.in, n, timeout, cancel)) return st;
            if (!n) s.closed = true;
            continue;
        }
        if (r != SEC_E_OK && r != SEC_I_CONTEXT_EXPIRED && r != SEC_I_RENEGOTIATE) return TlsProblem(r);
        std::string rest;
        for (auto& x : b) {
            if (x.BufferType == SECBUFFER_DATA && x.cbBuffer && r == SEC_E_OK) s.plain.append((const char*)x.pvBuffer, x.cbBuffer);
            if (x.BufferType == SECBUFFER_EXTRA && x.cbBuffer) rest = s.in.substr(s.in.size() - x.cbBuffer);
        }
        s.in = rest;
        if (r == SEC_I_CONTEXT_EXPIRED) { s.closed = true; s.in.clear(); }
        if (r == SEC_I_RENEGOTIATE)
            if (Status st = Handshake(*this, s.s, s.client->host, s.client->cred_, s.ctx, s.context, s.in, true)) return st;
    }
}

Status NetStream::Write(const char* p, size_t size) {
    State& s = *s_;
    if (s.s == INVALID_SOCKET) return Lost();
    if (!s.tls) return RawWrite(s.s, p, size, timeout, cancel);
    std::string out;
    while (size) {
        size_t n = std::min<size_t>(size, s.sizes.cbMaximumMessage), head = s.sizes.cbHeader;
        out.assign(head + n + s.sizes.cbTrailer, '\0');
        memcpy(out.data() + head, p, n);
        SecBuffer b[4] = {{(ULONG)head, SECBUFFER_STREAM_HEADER, out.data()}, {(ULONG)n, SECBUFFER_DATA, out.data() + head},
                          {s.sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, out.data() + head + n}, {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc d{SECBUFFER_VERSION, 4, b};
        SECURITY_STATUS r = Net().sec->EncryptMessage(&s.ctx, 0, &d, 0);
        if (r != SEC_E_OK) return TlsProblem(r);
        if (Status st = RawWrite(s.s, out.data(), b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer, timeout, cancel)) return st;
        p += n;
        size -= n;
    }
    return {};
}

void NetStream::Finish() {
    State& s = *s_;
    if (s.s == INVALID_SOCKET) return;
    if (s.tls) {  // the announcement that nothing follows
        const Api& n = Net();
        DWORD kind = SCHANNEL_SHUTDOWN;
        SecBuffer b{sizeof kind, SECBUFFER_TOKEN, &kind}, o{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc d{SECBUFFER_VERSION, 1, &b}, od{SECBUFFER_VERSION, 1, &o};
        n.sec->ApplyControlToken(&s.ctx, &d);
        ULONG attr = 0;
        TimeStamp ts;
        n.sec->InitializeSecurityContextW((CredHandle*)s.client->cred_, &s.ctx, nullptr, ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM | ISC_REQ_CONFIDENTIALITY, 0, 0,
                                          nullptr, 0, &s.ctx, &od, &attr, &ts);
        if (o.pvBuffer) {
            RawWrite(s.s, (const char*)o.pvBuffer, o.cbBuffer, 5000, cancel);
            n.sec->FreeContextBuffer(o.pvBuffer);
        }
    }
    Net().shutdown(s.s, SD_SEND);
}

}  // namespace core
