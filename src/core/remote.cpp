#include "core/remote.h"

#include <wincred.h>

#include <algorithm>
#include <map>
#include <mutex>

#include "core/i18n.h"
#include "core/path_util.h"

namespace core {

namespace {

struct Idle { std::unique_ptr<RemoteFs> fs; ULONGLONG since = 0; };
struct Session {
    RemoteServer info;
    std::wstring password;
    bool known = false, save = false;  // password: there is one; it is to be saved once it has worked
    unsigned epoch = 0;                // counts the calls of RemoteDisconnect
    std::vector<Idle> idle;
    std::shared_ptr<std::mutex> dial = std::make_shared<std::mutex>();  // one login at a time, so that nothing is asked twice
};
struct World {
    std::mutex lock;
    std::map<std::wstring, Session> all;
    std::function<void(RemoteAsk&)> ask;
    std::wstring hosts;
};
World& W() {
    static World& w = *new World;  // never destroyed: threads may outlive main
    return w;
}
constexpr size_t kMaxIdle = 2;

std::wstring CredName(const std::wstring& base) { return L"HDir:" + base; }
bool ReadSaved(const std::wstring& base, std::wstring& password) {
    PCREDENTIALW c = nullptr;
    if (!CredReadW(CredName(base).c_str(), CRED_TYPE_GENERIC, 0, &c)) return false;
    password.assign((const wchar_t*)c->CredentialBlob, c->CredentialBlobSize / sizeof(wchar_t));
    if (c->CredentialBlobSize) SecureZeroMemory(c->CredentialBlob, c->CredentialBlobSize);
    CredFree(c);
    return true;
}
void Wipe(std::wstring& s) {
    if (!s.empty()) SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
    s.clear();
}

}  // namespace

// ---- Names ----

std::string ToUtf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring FromUtf8(const std::string& s, bool* valid) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), (int)s.size(), nullptr, 0);
    if (valid) *valid = n || s.empty();
    if (!n) n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}
std::string RemoteFs::Encode(const std::wstring& s) const { return ToUtf8(s); }
std::wstring RemoteFs::Decode(const std::string& s) const { return FromUtf8(s); }

FILETIME FromUnix(long long t) {
    unsigned long long v = (unsigned long long)(t + 11644473600ll) * 10000000ull;
    return {(DWORD)v, (DWORD)(v >> 32)};
}

bool BadRemoteName(const std::string& n) {
    return n.empty() || n == "." || n == ".." || n.find_first_of(std::string("/\r\n\0", 4)) != std::string::npos;
}

Status Refused(const std::wstring& said) {
    std::wstring s = said.substr(0, 300);
    for (auto& c : s) if (c < 32) c = L' ';
    return {ERR_REMOTE, s.empty() ? std::wstring(Tr(L"The server refused to do this.")) : Tr(L"The server refused: {0}", s)};
}

bool ParseRemote(const std::wstring& path, RemoteAddress& a) {
    if (!IsRemote(path)) return false;
    std::wstring base = RemoteBase(path);
    size_t n = base.find(L"://"), at = base.rfind(L'@');
    a = {};
    a.scheme = base.substr(0, n);
    a.host = base.substr(at == std::wstring::npos ? n + 3 : at + 1);
    if (at != std::wstring::npos) a.user = base.substr(n + 3, at - n - 3);
    a.port = a.scheme == L"sftp" ? 22 : 21;
    if (a.host.empty()) return false;
    bool v6 = a.host[0] == L'[';
    if (size_t colon = a.host.find(L':', v6 ? std::min(a.host.find(L']'), a.host.size()) : 0); colon != std::wstring::npos) {
        std::wstring p = a.host.substr(colon + 1);
        if (p.empty() || p.size() > 5 || p.find_first_not_of(L"0123456789") != std::wstring::npos) return false;
        a.port = _wtoi(p.c_str());
        a.host.resize(colon);
    }
    if (a.port < 1 || a.port > 65535 || a.host.empty()) return false;
    for (wchar_t c : a.user) if (c < 32 || c == L'"') return false;
    // It becomes an argument of ssh.exe: nothing that could be taken for an option or end the argument.
    if (v6 && (a.host.back() != L']' || a.host.size() < 4)) return false;
    std::wstring h = v6 ? a.host.substr(1, a.host.size() - 2) : a.host;
    if (h[0] == L'-') return false;
    return std::all_of(h.begin(), h.end(), [&](wchar_t c) { return iswalnum(c) || c == L'.' || c == L'-' || c == L'_' || (v6 && (c == L':' || c == L'%')); });
}

// ---- Sessions ----

void SetRemoteAsker(std::function<void(RemoteAsk&)> ask) {
    std::lock_guard<std::mutex> l(W().lock);
    W().ask = std::move(ask);
}
bool AskRemote(RemoteAsk& a) {
    std::function<void(RemoteAsk&)> f;
    {
        std::lock_guard<std::mutex> l(W().lock);
        f = W().ask;
    }
    if (f) f(a);
    return a.ok;
}

void SetRemoteServer(const RemoteServer& s) {
    std::lock_guard<std::mutex> l(W().lock);
    W().all[RemoteBase(s.url)].info = s;
}
RemoteServer GetRemoteServer(const std::wstring& base) {
    std::lock_guard<std::mutex> l(W().lock);
    auto i = W().all.find(base);
    RemoteServer s = i == W().all.end() ? RemoteServer{} : i->second.info;
    if (s.url.empty()) s.url = base;
    return s;
}
void SetKnownHostsFile(const std::wstring& f) {
    std::lock_guard<std::mutex> l(W().lock);
    W().hosts = f;
}
std::wstring KnownHostsFile() {
    std::lock_guard<std::mutex> l(W().lock);
    return W().hosts;
}

void SetRemotePassword(const std::wstring& base, const std::wstring& password, bool save) {
    std::lock_guard<std::mutex> l(W().lock);
    Session& s = W().all[base];
    Wipe(s.password);
    s.password = password;
    s.known = !password.empty();
    s.save = save;
}
bool HasSavedPassword(const std::wstring& base) {
    std::wstring p;
    bool yes = ReadSaved(base, p);
    Wipe(p);
    return yes;
}
void DeleteSavedPassword(const std::wstring& base) {
    std::lock_guard<std::mutex> l(W().lock);
    if (auto i = W().all.find(base); i != W().all.end()) i->second.save = false;  // nor may a connection being made write it again
    CredDeleteW(CredName(base).c_str(), CRED_TYPE_GENERIC, 0);
}
void DeleteKnownHosts() {
    if (std::wstring f = KnownHostsFile(); !f.empty()) DeleteFileW(f.c_str());
}

bool PasswordFor(const std::wstring& base, bool wrong, std::wstring& password) {
    if (!wrong) {
        {
            std::lock_guard<std::mutex> l(W().lock);
            Session& s = W().all[base];
            if (s.known) { password = s.password; return true; }
        }
        if (ReadSaved(base, password)) return true;
    }
    RemoteAsk a{RemoteAsk::Password, base, L"", L"", wrong, L"", false};
    if (!AskRemote(a)) return false;
    password = a.answer;
    std::lock_guard<std::mutex> l(W().lock);
    Session& s = W().all[base];
    s.password = password;
    s.known = true;
    return true;
}
void PasswordWorked(const std::wstring& base) {
    std::lock_guard<std::mutex> l(W().lock);
    Session& s = W().all[base];
    if (!s.known || !s.save) return;
    std::wstring name = CredName(base);
    CREDENTIALW c{};
    c.Type = CRED_TYPE_GENERIC;
    c.TargetName = name.data();
    c.CredentialBlob = (LPBYTE)s.password.data();
    c.CredentialBlobSize = (DWORD)(s.password.size() * sizeof(wchar_t));
    c.Persist = CRED_PERSIST_LOCAL_MACHINE;
    c.UserName = name.data();
    if (CredWriteW(&c, 0)) s.save = false;
}

void RemoteDisconnect(const std::wstring& base) {
    std::vector<Idle> gone;  // closed after the lock is released, as it may take a moment
    std::lock_guard<std::mutex> l(W().lock);
    auto i = W().all.find(base);
    if (i == W().all.end()) return;
    gone.swap(i->second.idle);
    ++i->second.epoch;
    Wipe(i->second.password);
    i->second.known = i->second.save = false;
}

RemoteLease::~RemoteLease() {
    if (!fs_ || fs_->broken) return;
    fs_->cancel = nullptr;
    std::unique_ptr<RemoteFs> surplus;
    std::lock_guard<std::mutex> l(W().lock);
    Session& s = W().all[base_];
    if (s.epoch != epoch_) { surplus = std::move(fs_); return; }  // the user has disconnected meanwhile
    s.idle.push_back({std::move(fs_), GetTickCount64()});
    if (s.idle.size() > kMaxIdle) {
        surplus = std::move(s.idle.front().fs);
        s.idle.erase(s.idle.begin());
    }
}

// Takes an earlier connection that is still alive.
bool RemoteLease::Reuse() {
    for (;;) {
        Idle i;
        {
            std::lock_guard<std::mutex> l(W().lock);
            Session& s = W().all[base_];
            epoch_ = s.epoch;
            if (s.idle.empty()) return false;
            i = std::move(s.idle.back());
            s.idle.pop_back();
        }
        i.fs->cancel = cancel_;
        if (GetTickCount64() - i.since > 15000 && i.fs->Ping()) continue;
        fs_ = std::move(i.fs);
        return true;
    }
}

Status RemoteLease::Open() {
    if (fs_ && !fs_->broken) return {};
    fs_.reset();
    if (Reuse()) return {};
    std::shared_ptr<std::mutex> dial;
    {
        std::lock_guard<std::mutex> l(W().lock);
        dial = W().all[base_].dial;
    }
    while (!dial->try_lock()) {
        if (cancel_ && *cancel_) return {ERROR_CANCELLED, L""};
        Sleep(20);
    }
    std::lock_guard<std::mutex> one(*dial, std::adopt_lock);
    if (cancel_ && *cancel_) return {ERROR_CANCELLED, L""};
    if (Reuse()) return {};
    RemoteAddress a;
    Status st;
    if (!ParseRemote(base_, a)) return {ERROR_INVALID_NAME, Tr(L"This is not a valid address of a server.")};
    fs_ = a.scheme == L"sftp" ? ConnectSftp(base_, cancel_, st) : ConnectFtp(base_, cancel_, st);
    if (st) fs_.reset();
    return st;
}

// ---- Lists ----

ListResult ListRemote(const std::wstring& path, ListOptions opt, const std::atomic<bool>* cancel, std::wstring& real) {
    ListResult r;
    real = path;
    RemoteLease c(RemoteBase(path), cancel);
    std::vector<RemoteEntry> all;
    Status st;
    for (int turn = 0; turn < 2; ++turn) {  // an idle connection may turn out to be dead
        all.clear();
        if ((st = c.Open())) break;
        std::string dir = c.fs().Encode(RemotePart(path));
        if (dir.empty() && !(st = c.fs().Home(dir))) {
            if (dir.empty() || dir[0] != '/') dir = "/" + dir;
            real = NormalizePath(RemoteBase(path) + c.fs().Decode(dir));
        }
        if (!st) st = c.fs().List(dir, all);
        if (!st || !c.fs().broken || st.code == ERROR_CANCELLED) break;
    }
    if (st) {
        r.error = st.code;
        r.note = st.text;
        return r;
    }
    for (auto& e : all) {
        if (e.name[0] == L'.') e.attr |= FILE_ATTRIBUTE_HIDDEN;
        if ((!opt.showHidden && e.isHidden()) || (opt.dirsOnly && !e.isDir())) continue;
        if (e.isDir()) e.size = 0;
        e.key = SortKey(e.name);
        r.entries.push_back(std::move((Entry&)e));
    }
    return r;
}

}  // namespace core
