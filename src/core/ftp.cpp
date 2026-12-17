#include "core/ftp.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "core/i18n.h"
#include "core/net.h"
#include "core/path_util.h"

namespace core {

// ---- Parsing ----

static FILETIME Time(int y, int mo, int d, int h, int mi, int s) {
    SYSTEMTIME t{(WORD)y, (WORD)mo, 0, (WORD)d, (WORD)h, (WORD)mi, (WORD)s, 0};
    FILETIME f{};
    SystemTimeToFileTime(&t, &f);
    return f;
}
static bool Digits(const std::string& s) { return !s.empty() && s.size() < 20 && s.find_first_not_of("0123456789") == std::string::npos; }

bool ParseMlsd(const std::string& line, FtpLine& o) {
    size_t sp = line.find(' ');
    if (sp == std::string::npos) return false;
    o = {};
    o.name = line.substr(sp + 1);
    bool typed = false;
    for (size_t i = 0; i < sp;) {
        size_t e = std::min(line.find(';', i), sp), eq = line.find('=', i);
        if (eq < e) {
            std::string key = line.substr(i, eq - i), v = line.substr(eq + 1, e - eq - 1), low = v;
            for (auto& c : key) c = (char)tolower(c);
            for (auto& c : low) c = (char)tolower(c);
            if (key == "type") {
                if (low == "cdir" || low == "pdir") return false;
                typed = true;
                o.dir = low == "dir";
                o.link = low.rfind("os.unix=slink", 0) == 0 || low.rfind("os.unix=symlink", 0) == 0;
            } else if (key == "size" && Digits(v)) {
                o.size = strtoull(v.c_str(), nullptr, 10);
                o.sized = true;
            } else if (key == "modify" && v.size() >= 14 && Digits(v.substr(0, 14))) {
                auto n = [&](int a, int k) { return atoi(v.substr(a, k).c_str()); };
                o.mtime = Time(n(0, 4), n(4, 2), n(6, 2), n(8, 2), n(10, 2), n(12, 2));
            } else if (key == "unix.mode") {
                o.mode = (int)strtol(v.c_str(), nullptr, 8) & 07777;
            }
        }
        i = e + 1;
    }
    return typed;
}

bool ParseList(const std::string& line, const SYSTEMTIME& now, FtpLine& o) {
    o = {};
    struct Word { std::string s; size_t end; };
    std::vector<Word> w;
    for (size_t i = 0; i < line.size() && w.size() < 12;) {
        size_t a = line.find_first_not_of(' ', i);
        if (a == std::string::npos) break;
        size_t e = std::min(line.find(' ', a), line.size());
        w.push_back({line.substr(a, e - a), e});
        i = e;
    }
    auto clock = [](const std::string& s, int& h, int& m) { return sscanf(s.c_str(), "%2d:%2d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60; };
    if (line.empty() || w.size() < 4) return false;
    int a, b, c, h = 0, m = 0;

    if (isdigit((unsigned char)line[0]) && sscanf(w[0].s.c_str(), "%d-%d-%d", &a, &b, &c) == 3 && clock(w[1].s, h, m)) {  // 01-31-24  10:20PM  <DIR>  name
        if (a > 1000) { int y = a; a = b; b = c; c = y; }
        if (c < 100) c += c < 70 ? 2000 : 1900;
        char last = (char)toupper(w[1].s.back()), half = w[1].s.size() > 2 ? (char)toupper(w[1].s[w[1].s.size() - 2]) : ' ';
        if (last == 'M' && half == 'P' && h < 12) h += 12;
        if (last == 'M' && half == 'A' && h == 12) h = 0;
        o.mtime = Time(c, a, b, h, m, 0);
        o.dir = w[2].s == "<DIR>";
        o.link = w[2].s == "<JUNCTION>" || w[2].s == "<SYMLINK>" || w[2].s == "<SYMLINKD>";
        if (!o.dir && !o.link && !Digits(w[2].s)) return false;
        o.sized = !o.dir && !o.link;
        o.size = o.sized ? strtoull(w[2].s.c_str(), nullptr, 10) : 0;
        size_t at = line.find_first_not_of(' ', w[2].end);
        if (at == std::string::npos) return false;
        o.name = line.substr(at);
        return true;
    }

    if (!strchr("-dlbcps", line[0]) || w[0].s.size() < 10) return false;  // drwxr-xr-x 2 user group 4096 Jan 31 10:20 name
    static const char* const months[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
    size_t end = 0;
    for (size_t i = 3; i + 1 < w.size() && !end; ++i) {
        if (!Digits(w[i - 1].s)) continue;
        if (sscanf(w[i].s.c_str(), "%4d-%2d-%2d", &a, &b, &c) == 3 && w[i].s.size() == 10 && clock(w[i + 1].s, h, m)) {
            o.mtime = Time(a, b, c, h, m, 0);
            end = w[i + 1].end;
        } else if (i + 2 < w.size()) {
            std::string mon = w[i].s.substr(0, 3);
            for (auto& x : mon) x = (char)tolower(x);
            int month = (int)(std::find(months, months + 12, mon) - months) + 1, day = atoi(w[i + 1].s.c_str());
            if (month > 12 || day < 1 || day > 31) continue;
            int year = now.wYear;
            if (clock(w[i + 2].s, h, m)) {  // without the year for the last months. One day ahead: another time zone
                if (month * 31 + day > now.wMonth * 31 + now.wDay + 1) --year;
            } else if (Digits(w[i + 2].s) && w[i + 2].s.size() == 4) {
                year = atoi(w[i + 2].s.c_str());
            } else continue;
            o.mtime = Time(year, month, day, h, m, 0);
            end = w[i + 2].end;
        }
        o.size = strtoull(w[i - 1].s.c_str(), nullptr, 10);
    }
    if (!end || end + 1 >= line.size()) return false;
    o.name = line.substr(end + 1);
    o.dir = line[0] == 'd';
    o.link = line[0] == 'l';
    o.sized = line[0] == '-';
    if (o.link) if (size_t to = o.name.find(" -> "); to != std::string::npos) o.name.resize(to);
    o.mode = 0;
    for (int i = 1; i < 10; ++i) if (line[(size_t)i] != '-' && line[(size_t)i] != 'S' && line[(size_t)i] != 'T') o.mode |= 1 << (9 - i);
    return true;
}

int PasvPort(const std::string& r) {  // 227 Entering Passive Mode (127,0,0,1,200,13)
    for (size_t i = 4; i < r.size(); ++i) {
        int v[6];
        if (isdigit((unsigned char)r[i]) && sscanf(r.c_str() + i, "%d,%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6)
            return std::all_of(v, v + 6, [](int x) { return x >= 0 && x < 256; }) ? v[4] * 256 + v[5] : 0;
    }
    return 0;
}
int EpsvPort(const std::string& r) {  // 229 Entering Extended Passive Mode (|||51213|)
    size_t i = r.find('(');
    if (i == std::string::npos || i + 4 >= r.size()) return 0;
    char d = r[i + 1];
    if (r[i + 2] != d || r[i + 3] != d) return 0;
    int p = atoi(r.c_str() + i + 4);
    return p > 0 && p < 65536 ? p : 0;
}

// ---- Connection ----

namespace {

class FtpClient : public RemoteFs {
public:
    ~FtpClient() override {
        if (broken) return;
        cancel = nullptr;
        ctl_.timeout = 500;
        Send("QUIT");
    }

    Status Login(const std::wstring& base, const std::wstring& password) {
        RemoteAddress a;
        ParseRemote(base, a);
        base_ = base;
        bool secure = a.scheme == L"ftps";
        if (Status st = ctl_.Connect(a.host, a.port)) return st;
        tls_.host = a.host[0] == L'[' ? a.host.substr(1, a.host.size() - 2) : a.host;
        tls_.ask = [base](const std::wstring& why, const std::wstring& print) {
            RemoteServer s = GetRemoteServer(base);
            if (s.certificate == print) return true;
            RemoteAsk q{RemoteAsk::Certificate, base, why, print, false, L"", false};
            if (!s.certificate.empty()) q.text = Tr(L"This is not the certificate that you accepted earlier.") + (L"\n" + why);
            if (!AskRemote(q)) return false;
            s = GetRemoteServer(base);
            s.certificate = print;
            SetRemoteServer(s);
            return true;
        };
        int code;
        std::string text;
        if (secure && a.port == 990) {  // encrypted from the first byte
            if (Status st = ctl_.StartTls(tls_)) return st;
            encrypted_ = true;
        }
        do if (Status st = Reply(code, text)) return st;
        while (code / 100 == 1);
        if (code / 100 != 2) return Refused(Decode(text));
        if (secure && !encrypted_) {
            if (Status st = Do("AUTH TLS", code, text)) return st;
            // Never on without: the password would be readable by everyone on the way.
            if (code != 234) return {ERR_REMOTE_TRUST, Tr(L"This server does not offer encryption. Nothing was sent to it.")};
            if (!in_.empty()) return {ERR_REMOTE_PROTOCOL, Tr(L"The server sent an answer that makes no sense.")};
            if (Status st = ctl_.StartTls(tls_)) return st;
            encrypted_ = true;
        }
        std::string user = a.user.empty() ? "anonymous" : ToUtf8(a.user), pass = a.user.empty() ? "anonymous@" : ToUtf8(password);
        if (pass.find_first_of(std::string("\r\n\0", 3)) != std::string::npos) return {ERR_REMOTE_LOGIN, L""};
        if (Status st = Do("USER " + user, code, text)) return st;
        if (code == 331 || code == 332) {
            Status st = Do("PASS " + pass, code, text);
            SecureZeroMemory(pass.data(), pass.size());
            if (st) return st;
        }
        if (code == 530) return {ERR_REMOTE_LOGIN, Tr(L"The user name or the password is wrong.")};
        if (code / 100 != 2) return Refused(Decode(text));
        if (encrypted_) {
            if (Status st = Do("PBSZ 0", code, text)) return st;
            if (Status st = Do("PROT P", code, text)) return st;
            if (code / 100 != 2) return {ERR_REMOTE_TRUST, Tr(L"This server cannot encrypt the files.")};
        }
        if (Status st = Do("FEAT", code, text)) return st;
        if (code / 100 == 2) {
            std::string up = text;
            for (auto& c : up) c = (char)toupper(c);
            auto has = [&](const char* f) { return up.find("\n " + std::string(f)) != std::string::npos; };
            mlsd_ = has("MLST") || has("MLSD");
            size_ = has("SIZE");
            mfmt_ = has("MFMT");
            utf8_ = has("UTF8");
        }
        acp_ = !utf8_ && GetRemoteServer(base).oldNames;
        if (utf8_) if (Status st = Do("OPTS UTF8 ON", code, text)) return st;
        if (Status st = Do("TYPE I", code, text)) return st;
        if (!mlsd_) {
            if (Status st = Do("SYST", code, text)) return st;
            dashA_ = text.find("UNIX") != std::string::npos;
        }
        return {};
    }

    Status Home(std::string& path) override {
        std::string t;
        if (Status st = Want("PWD", t)) return st;
        size_t a = t.find('"');
        path.clear();
        for (size_t i = a + 1; a != std::string::npos && i < t.size(); ++i) {
            if (t[i] == '"' && (i + 1 >= t.size() || t[++i] != '"')) break;
            path += t[i];
        }
        return {};
    }

    Status List(const std::string& dir, std::vector<RemoteEntry>& out) override {
        std::string t, data;
        if (Status st = Want("CWD " + dir, t)) return st;
        bool m = mlsd_;
        Status st = Lines(m ? "MLSD" : dashA_ ? "LIST -a" : "LIST", data);
        if (st.code == ERR_REMOTE && m) { m = mlsd_ = false; st = Lines("LIST", data); }
        else if (!m && dashA_ && (st.code == ERR_REMOTE || (!st && data.empty()))) { dashA_ = false; st = Lines("LIST", data); }  // taken for a name
        if (st) return st;
        SYSTEMTIME now;
        GetSystemTime(&now);
        std::vector<std::string> links;
        std::vector<FtpLine> all;
        bool foreign = false;
        for (size_t i = 0; i < data.size();) {
            size_t e = std::min(data.find('\n', i), data.size());
            std::string line = data.substr(i, e - i);
            i = e + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            FtpLine l;
            if (!(m ? ParseMlsd(line, l) : ParseList(line, now, l)) || BadRemoteName(l.name)) continue;
            bool valid;
            FromUtf8(l.name, &valid);
            foreign |= !valid;
            all.push_back(std::move(l));
        }
        if (foreign && !utf8_ && !acp_) {  // an old server
            acp_ = true;
            RemoteServer known = GetRemoteServer(base_);
            known.oldNames = true;
            SetRemoteServer(known);
        }
        int asked = 0;
        for (auto& l : all) {
            RemoteEntry r;
            r.name = Decode(l.name);
            r.size = l.size;
            r.sized = l.sized && !l.link;
            r.mtime = l.mtime;
            r.mode = l.mode;
            r.link = l.link;
            if (l.link && asked < 30) {  // what does it lead to?
                ++asked;
                int code;
                if ((st = Do("CWD " + (dir.back() == '/' ? dir : dir + "/") + l.name, code, t))) return st;
                l.dir = code / 100 == 2;
            }
            r.attr = l.dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            out.push_back(std::move(r));
        }
        return {};
    }

    Status Exists(const std::string& path, bool& yes) override {
        int code;
        std::string t;
        yes = false;
        if (mlsd_) {
            if (Status st = Do("MLST " + path, code, t)) return st;
            if (code / 100 == 2) { yes = true; return {}; }
            if (code == 550) return {};
        }
        size_t i = path.rfind('/');
        std::vector<RemoteEntry> v;
        if (Status st = List(i ? path.substr(0, i) : "/", v)) return st;
        std::wstring name = Decode(path.substr(i + 1));
        yes = std::any_of(v.begin(), v.end(), [&](auto& e) { return e.name == name; });
        return {};
    }

    Status Get(const std::string& path, const Sink& to) override {
        return Receive("RETR " + path, to);
    }

    Status Put(const std::string& path, const Source& from) override {
        NetStream d;
        if (Status st = OpenData("STOR " + path, d)) return st;
        std::vector<char> b(1 << 18);
        unsigned long long sent = 0;
        Status st;
        for (size_t n = 0;;) {
            if (DWORD err = from(b.data(), b.size(), n)) { st = {err, L""}; break; }
            if (!n || (st = d.Write(b.data(), n))) break;
            sent += n;
        }
        if (!st) {
            d.Finish();
            char rest[64];
            size_t n;
            d.timeout = 5000;
            d.Read(rest, sizeof rest, n);  // until the server has closed as well, or the last bytes could be lost
        }
        d.Close();
        if (Status end = Done(st); end) return end;
        int code;
        std::string t;
        if (!size_) return {};
        if ((st = Do("SIZE " + path, code, t))) return st;
        if (code == 213 && t.size() > 4 && Digits(t.substr(4)) && strtoull(t.c_str() + 4, nullptr, 10) != sent)
            return {ERR_REMOTE, Tr(L"Not all of the file arrived on the server.")};
        return {};
    }

    Status MakeDir(const std::string& p) override { std::string t; return Want("MKD " + p, t); }
    Status RemoveFile(const std::string& p) override { std::string t; return Want("DELE " + p, t); }
    Status RemoveDir(const std::string& p) override { std::string t; return Want("RMD " + p, t); }
    Status Rename(const std::string& from, const std::string& to, bool) override {
        int code;
        std::string t;
        if (Status st = Do("RNFR " + from, code, t)) return st;
        if (code != 350) return Refused(Decode(t));
        return Want("RNTO " + to, t);
    }
    void SetMeta(const std::string& p, const FILETIME* m, int mode) override {
        int code;
        std::string t;
        SYSTEMTIME s;
        if (m && mfmt_ && FileTimeToSystemTime(m, &s)) {
            char b[32];
            snprintf(b, sizeof b, "MFMT %04d%02d%02d%02d%02d%02d ", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
            if (Do(b + p, code, t)) return;
        }
        if (mode >= 0) {
            char b[32];
            snprintf(b, sizeof b, "SITE CHMOD %03o ", mode & 07777);
            Do(b + p, code, t);
        }
    }
    Status Ping() override { int code; std::string t; return Do("NOOP", code, t); }

    std::string Encode(const std::wstring& w) const override {
        if (!acp_) return ToUtf8(w);
        std::string s(w.size() * 2 + 1, '\0');
        s.resize((size_t)WideCharToMultiByte(CP_ACP, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr));
        return s;
    }
    std::wstring Decode(const std::string& s) const override {
        if (!acp_) return FromUtf8(s);
        std::wstring w(s.size(), L'\0');
        w.resize((size_t)MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), w.data(), (int)w.size()));
        return w;
    }

    void Begin(const std::atomic<bool>* c) { cancel = c; }

private:
    Status Break(Status st) { broken = true; return st; }

    Status Send(const std::string& cmd) {
        if (broken) return {ERROR_NETNAME_DELETED, Tr(L"The connection to the server was lost.")};
        // A line break in a name would begin another command.
        if (cmd.find_first_of(std::string("\r\n\0", 3)) != std::string::npos) return {ERROR_INVALID_NAME, L""};
        ctl_.cancel = cancel;
        Status st = ctl_.Write((cmd + "\r\n").data(), cmd.size() + 2);
        return st ? Break(st) : st;
    }

    Status Line(std::string& line) {
        for (;;) {
            if (size_t e = in_.find('\n'); e != std::string::npos) {
                line = in_.substr(0, e);
                in_.erase(0, e + 1);
                while (!line.empty() && line.back() == '\r') line.pop_back();
                return {};
            }
            if (in_.size() > 1 << 16) return Break({ERR_REMOTE_PROTOCOL, Tr(L"The server sent an answer that makes no sense.")});
            char b[4096];
            size_t n = 0;
            ctl_.cancel = cancel;
            if (Status st = ctl_.Read(b, sizeof b, n)) return Break(st);
            if (!n) return Break({ERROR_NETNAME_DELETED, Tr(L"The connection to the server was lost.")});
            in_.append(b, n);
        }
    }
    // text: the whole answer, its lines separated by \n, with the code at the beginning.
    Status Reply(int& code, std::string& text) {
        if (Status st = Line(text)) return st;
        if (text.size() < 3 || !Digits(text.substr(0, 3))) return Break({ERR_REMOTE_PROTOCOL, Tr(L"The server sent an answer that makes no sense.")});
        code = atoi(text.substr(0, 3).c_str());
        if (text.size() > 3 && text[3] == '-') {
            std::string end = text.substr(0, 3) + " ", line;
            do {
                if (Status st = Line(line)) return st;
                text += "\n" + line;
                if (text.size() > 1 << 20) return Break({ERR_REMOTE_PROTOCOL, Tr(L"The server sent an answer that makes no sense.")});
            } while (line.compare(0, 4, end) && line != end.substr(0, 3));
        }
        if (code == 421) return Break(Refused(Decode(text)));  // it is about to close
        return {};
    }
    Status Do(const std::string& cmd, int& code, std::string& text) {
        if (Status st = Send(cmd)) return st;
        return Reply(code, text);
    }
    Status Want(const std::string& cmd, std::string& text) {
        int code;
        if (Status st = Do(cmd, code, text)) return st;
        return code / 100 == 2 ? Status{} : Refused(Decode(text));
    }

    Status OpenData(const std::string& cmd, NetStream& d) {
        int code, port = 0;
        std::string t;
        for (bool ext : {ctl_.v6(), !ctl_.v6()}) {
            if (Status st = Do(ext ? "EPSV" : "PASV", code, t)) return st;
            if (code / 100 == 2) port = ext ? EpsvPort(t) : PasvPort(t);
            if (port) break;
        }
        if (!port) return Refused(Decode(t));
        d.cancel = cancel;
        if (Status st = d.ConnectSame(ctl_, port)) {
            if (st.code == ERROR_CANCELLED) return Break(st);
            return {st.code, Tr(L"The connection for the files could not be made. A firewall may block it.")};
        }
        if (Status st = Do(cmd, code, t)) return st;
        if (code / 100 != 1) return Refused(Decode(t));
        if (encrypted_) if (Status st = d.StartTls(tls_)) { d.Close(); return Done(st); }
        return {};
    }
    // The answer after the data. st: how the transfer went; after a cancel the connection is kept when possible.
    Status Done(Status st) {
        int code = 0;
        std::string t;
        if (st) {
            auto* c = cancel;
            cancel = nullptr;
            ctl_.timeout = 5000;
            Status end = Reply(code, t);
            ctl_.timeout = 30000;
            cancel = c;
            return !end && code / 100 >= 4 && st.code == ERROR_NETNAME_DELETED ? Refused(Decode(t)) : st;  // the server knows better why
        }
        ctl_.timeout = 120000;  // it may have to write all of it to its disk first
        Status end = Reply(code, t);
        ctl_.timeout = 30000;
        if (end) return end;
        return code / 100 == 2 ? Status{} : Refused(Decode(t));
    }
    Status Receive(const std::string& cmd, const Sink& to) {
        NetStream d;
        if (Status st = OpenData(cmd, d)) return st;
        std::vector<char> b(1 << 18);
        Status st;
        for (size_t n = 0;;) {
            if ((st = d.Read(b.data(), b.size(), n)) || !n) break;
            if (DWORD err = to(b.data(), n)) { st = {err, L""}; break; }
        }
        d.Close();
        return Done(st);
    }
    Status Lines(const std::string& cmd, std::string& data) {
        data.clear();
        return Receive(cmd, [&](const char* p, size_t n) -> DWORD {
            data.append(p, n);
            return data.size() > 256u << 20 ? ERROR_NOT_ENOUGH_MEMORY : 0;
        });
    }

    TlsClient tls_;  // before the stream, which uses it until its end
    NetStream ctl_;
    std::wstring base_;
    std::string in_;
    bool encrypted_ = false, mlsd_ = false, size_ = false, mfmt_ = false, utf8_ = false, acp_ = false, dashA_ = false;
};

}  // namespace

std::unique_ptr<RemoteFs> ConnectFtp(const std::wstring& base, const std::atomic<bool>* cancel, Status& st) {
    RemoteAddress a;
    ParseRemote(base, a);
    if (a.scheme == L"ftp") {
        RemoteServer s = GetRemoteServer(base);
        RemoteAsk q{RemoteAsk::Plain, base, L"", L"", false, L"", false};
        if (!s.plainOk) {
            if (!AskRemote(q)) { st = {ERROR_CANCELLED, L""}; return nullptr; }
            s = GetRemoteServer(base);
            s.plainOk = true;
            SetRemoteServer(s);
        }
    }
    for (int turn = 0;; ++turn) {
        std::wstring password;
        if (!a.user.empty() && !PasswordFor(base, turn > 0, password)) { st = {ERROR_CANCELLED, L""}; return nullptr; }
        auto f = std::make_unique<FtpClient>();
        f->Begin(cancel);
        st = f->Login(base, password);
        if (!password.empty()) SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
        if (!st) {
            if (!a.user.empty()) PasswordWorked(base);
            return f;
        }
        if (st.code != ERR_REMOTE_LOGIN || turn >= 3 || a.user.empty()) return nullptr;
    }
}

}  // namespace core
