#include <windows.h>
#include <commdlg.h>

#include <algorithm>

#include "core/path_util.h"
#include "core/remote.h"
#include "ui/dialog.h"
#include "ui/tool_window.h"
#include "ui/tools.h"

namespace ui {
using namespace core;

namespace {

enum { V_KIND = 100, V_HOST, V_PORT, V_USER, V_PASSWORD, V_KEEP, V_FOLDER, V_NAME, V_KEY, V_BROWSE, V_CONNECT, V_SAVE, V_NEW, V_DELETE };
const std::vector<Msg> kKinds{Mark(L"SFTP (over SSH)"), Mark(L"FTPS (FTP with TLS)"), Mark(L"FTP (not encrypted)")};
constexpr const wchar_t* kSchemes[] = {L"sftp", L"ftps", L"ftp"};
constexpr const wchar_t* kDrop = L"  ▾";

std::wstring Trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t"), b = s.find_last_not_of(L" \t");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

class ServersWindow;
ServersWindow* shown = nullptr;

class ServersWindow : public ToolWindow {
public:
    ServersWindow(std::function<void(const std::wstring&)> connect, std::function<void()> changed) : connect_(std::move(connect)), changed_(std::move(changed)) {
        shown = this;
        Create(760, 560);
        grid_.SetRows((int)g.servers.size(), false);
        Load(g.servers.empty() ? -1 : 0);
        SetFocus(g.servers.empty() ? host_ : grid_.hwnd());
    }
    ~ServersWindow() override { shown = nullptr; }

private:
    std::wstring Title() const override { return Tr(L"Connect to a server"); }
    void Build() override {
        l_[0] = Label(Mark(L"Protocol"));
        kindB_ = Button(V_KIND, {});
        SetLabel(kindB_, kKinds[0], kDrop);
        l_[1] = Label(Mark(L"Server"));
        host_ = Edit(V_HOST, L"", Mark(L"Name or address"));
        l_[2] = Label(Mark(L"Port"));
        port_ = Edit(V_PORT, L"");
        l_[3] = Label(Mark(L"User name"));
        user_ = Edit(V_USER, L"");
        l_[4] = Label(Mark(L"Login password"));
        password_ = Edit(V_PASSWORD, L"");
        SendMessageW(password_, EM_SETPASSWORDCHAR, L'●', 0);
        keep_ = AddCheck(V_KEEP, Mark(L"Save the password in Windows"), false);
        l_[5] = Label(Mark(L"Key file"));
        key_ = Edit(V_KEY, L"", Mark(L"Only for SFTP, and only if you use one"));
        browse_ = Button(V_BROWSE, Mark(L"Choose a file"));
        l_[6] = Label(Mark(L"Folder"));
        folder_ = Edit(V_FOLDER, L"", Mark(L"Empty: where the server starts"));
        l_[7] = Label(Mark(L"Name shown"));
        name_ = Edit(V_NAME, L"");
        go_ = Button(V_CONNECT, Mark(L"Connect"), true);
        save_ = Button(V_SAVE, Mark(L"Save"));
        new_ = Button(V_NEW, Mark(L"New server"));
        delete_ = Button(V_DELETE, Mark(L"Delete"));
        grid_.columns = {{Mark(L"Name shown"), 220, DT_LEFT}, {Mark(L"Address"), 0, DT_LEFT}, {Mark(L"Login password"), 110, DT_LEFT}};
        grid_.empty = Mark(L"No servers yet. Fill in the fields above and connect.");
        grid_.text = [](int r, int c) -> std::wstring {
            const RemoteServer& s = g.servers[(size_t)r];
            if (c == 0) return s.name.empty() ? LeafName(RemoteBase(s.url) + L"/") : s.name;
            return c == 1 ? s.url : HasSavedPassword(RemoteBase(s.url)) ? Tr(L"saved") : L"";
        };
        grid_.icon = [](int) { return StockIcon(SIID_DRIVENET); };
        grid_.onClick = [this](int r, int) { Load(r); };
        grid_.onOpen = [this](int r) { Load(r); Command(V_CONNECT); };
        grid_.onKey = [this](int r, WPARAM k) {
            if (k == VK_DELETE) { Command(V_DELETE); return true; }
            int to = k == VK_UP ? r - 1 : k == VK_DOWN ? r + 1 : k == VK_HOME ? 0 : k == VK_END ? (int)g.servers.size() - 1 : -2;
            if (to == -2) return false;
            grid_.Select(to);
            Load(grid_.cursor());
            return true;
        };
        grid_.Create(hwnd_);
    }

    void Layout(int w, int h) override {
        int x = S(14), y = S(12), row = S(34), right = w - S(14), e = S(26), lab = 0, lab2 = 0;
        for (int i : {0, 3, 5, 6}) lab = std::max(lab, LabelW(l_[i], 70));
        for (int i : {1, 4, 7}) lab2 = std::max(lab2, LabelW(l_[i], 70));
        int mid = x + (right - x) * 45 / 100, left = mid - S(14) - x - lab, rest = right - mid - lab2;
        Place(l_[0], x, y, lab, e);
        Place(kindB_, x + lab, y, left, S(27));
        int pw = LabelW(l_[2], 30);
        Place(l_[1], mid, y, lab2, e);
        Place(host_, mid + lab2, y, rest - pw - S(66), e);
        Place(l_[2], right - pw - S(56), y, pw, e);
        Place(port_, right - S(56), y, S(56), e);
        y += row;
        Place(l_[3], x, y, lab, e);
        Place(user_, x + lab, y, left, e);
        Place(l_[4], mid, y, lab2, e);
        Place(password_, mid + lab2, y, rest, e);
        y += row - S(4);
        PlaceCheck(keep_, std::min(mid + lab2, right - CheckW(keep_)), y);
        y += row - S(2);
        int bw = ButtonWidth(browse_, 60);
        Place(l_[5], x, y, lab, e);
        Place(key_, x + lab, y, right - x - lab - bw - S(8), e);
        Place(browse_, right - bw, y, bw, S(27));
        y += row;
        Place(l_[6], x, y, lab, e);
        Place(folder_, x + lab, y, left, e);
        Place(l_[7], mid, y, lab2, e);
        Place(name_, mid + lab2, y, rest, e);
        y += row + S(4);
        int bx = x;
        for (HWND b : {go_, save_, new_, delete_}) {
            int b2 = ButtonWidth(b, b == go_ ? 110 : 80);
            Place(b, bx, y, b2, S(30));
            bx += b2 + S(8);
        }
        y += S(40);
        Place(grid_.hwnd(), x, y, right - x, h - y - S(40));
    }

    void SetKind(int k) {
        kind_ = k;
        SetLabel(kindB_, kKinds[(size_t)k], kDrop);
        EnableWindow(key_, !k);
        EnableWindow(browse_, !k);
        ShowHint();
    }
    void ShowHint() {
        Status(kind_ == 2 ? Tr(L"Without encryption, everyone on the way can read the password and the files.") : Tr(L"A password that is not saved is forgotten when HDir is closed."));
    }

    // Fills in the fields. -1: a new server.
    void Load(int r) {
        row_ = r;
        RemoteServer s = r < 0 ? RemoteServer{} : g.servers[(size_t)r];
        RemoteAddress a;
        if (r >= 0) ParseRemote(s.url, a);
        else a.scheme = L"sftp";
        SetKind(a.scheme == L"ftps" ? 1 : a.scheme == L"ftp" ? 2 : 0);
        SetWindowTextW(host_, a.host.c_str());
        SetWindowTextW(port_, !a.port || a.port == (kind_ ? 21 : 22) ? L"" : std::to_wstring(a.port).c_str());
        SetWindowTextW(user_, a.user.c_str());
        SetWindowTextW(folder_, r < 0 ? L"" : RemotePart(s.url).c_str());
        SetWindowTextW(name_, s.name.c_str());
        SetWindowTextW(key_, s.keyFile.c_str());
        SetWindowTextW(password_, L"");
        bool saved = r >= 0 && HasSavedPassword(RemoteBase(s.url));
        SendMessageW(keep_.box, BM_SETCHECK, saved ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(password_, EM_SETCUEBANNER, TRUE, (LPARAM)(saved ? Tr(L"saved") : Tr(L"Empty: ask when connecting")));
        EnableWindow(delete_, r >= 0);
    }

    // Takes over what is in the fields. false: something is wrong with it, and the user was told.
    bool Store() {
        auto fail = [this](const std::wstring& why, HWND at) {
            Status(why, true);
            SetFocus(at);
            return false;
        };
        std::wstring host = Trim(TextOf(host_)), port = Trim(TextOf(port_)), user = Trim(TextOf(user_)), folder = Trim(TextOf(folder_));
        if (IsRemote(host)) {  // a whole address was pasted
            std::wstring url = NormalizePath(host);
            RemoteAddress a;
            if (!ParseRemote(url, a)) return fail(Tr(L"This is not a valid address of a server."), host_);
            SetKind(a.scheme == L"ftps" ? 1 : a.scheme == L"ftp" ? 2 : 0);
            host = a.host;
            port = std::to_wstring(a.port);
            if (user.empty()) user = a.user;
            if (folder.empty()) folder = RemotePart(url);
        }
        if (host.empty()) return fail(Tr(L"Enter the name or the address of the server."), host_);
        if (host.find(L':') != std::wstring::npos && host[0] != L'[' && std::count(host.begin(), host.end(), L':') > 1) host = L"[" + host + L"]";  // IPv6
        if (user.find_first_of(L"/:\"") != std::wstring::npos)  // a colon would begin a password
            return fail(Tr(L"The user name contains a character that is not allowed."), user_);
        if (!folder.empty() && folder[0] != L'/') folder = L"/" + folder;
        RemoteServer s;
        s.url = NormalizePath(std::wstring(kSchemes[kind_]) + L"://" + (user.empty() ? L"" : user + L"@") + host + (port.empty() ? L"" : L":" + port) + folder);
        RemoteAddress a;
        if (!ParseRemote(s.url, a)) return fail(Tr(L"This is not a valid address of a server."), host_);
        s.name = Trim(TextOf(name_));
        if (!kind_) s.keyFile = Trim(TextOf(key_));
        std::erase(s.keyFile, L'"');
        if (!s.keyFile.empty() && GetFileAttributesW(s.keyFile.c_str()) == INVALID_FILE_ATTRIBUTES) return fail(Tr(L"The key file was not found."), key_);

        std::wstring base = RemoteBase(s.url), before = row_ < 0 ? L"" : RemoteBase(g.servers[(size_t)row_].url);
        RemoteServer known = GetRemoteServer(base);  // what was accepted belongs to the address
        s.certificate = known.certificate;
        s.plainOk = known.plainOk;
        s.oldNames = known.oldNames;
        if (row_ < 0)
            for (size_t i = 0; i < g.servers.size(); ++i) if (g.servers[i].url == s.url) row_ = (int)i;
        if (row_ < 0) {
            g.servers.push_back(s);
            row_ = (int)g.servers.size() - 1;
        } else g.servers[(size_t)row_] = s;
        SetRemoteServer(s);
        if (!before.empty() && before != base) Forget(before);

        std::wstring pw = TextOf(password_);
        bool keep = IsOn(keep_);
        if (known.keyFile != s.keyFile || !pw.empty()) RemoteDisconnect(base);  // what is open was made with the old ones
        if (!pw.empty() || (keep && !HasSavedPassword(base))) SetRemotePassword(base, pw, keep);
        if (!keep || !pw.empty()) DeleteSavedPassword(base);  // a new one is written once the server has accepted it
        if (!pw.empty()) SecureZeroMemory(pw.data(), pw.size() * sizeof(wchar_t));
        grid_.SetRows((int)g.servers.size(), true);
        grid_.Select(row_);
        changed_();
        return true;
    }
    // The saved password, unless another entry is for the same account.
    static void Forget(const std::wstring& base) {
        if (std::none_of(g.servers.begin(), g.servers.end(), [&](auto& s) { return RemoteBase(s.url) == base; })) DeleteSavedPassword(base);
    }

    void Command(int id) override {
        switch (id) {
            case IDCANCEL: PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
            case V_KIND: if (int k = PopupUnder(kindB_, kKinds, kind_); k >= 0) SetKind(k); break;
            case V_NEW: Load(-1); SetFocus(host_); break;
            case V_SAVE:
                if (!Store()) break;
                if (TextOf(password_).empty() || !IsOn(keep_)) Status(Tr(L"Saved."));
                else Status(Tr(L"Saved. The password is saved once the server has accepted it."));
                break;
            case V_CONNECT: {
                if (!Store()) break;
                std::wstring url = g.servers[(size_t)row_].url;
                auto connect = connect_;
                DestroyWindow(hwnd_);  // this object is gone from here on
                connect(url);
                break;
            }
            case V_DELETE: {
                if (row_ < 0) break;
                Dialog d;
                d.title = Tr(L"Delete");
                d.text = Tr(L"Remove this server from the list, with its saved password? Nothing changes on the server.") + (L"\n\n" + g.servers[(size_t)row_].url);
                d.buttons = {{IDOK, Tr(L"Delete")}, {IDCANCEL, Tr(L"Cancel")}};
                if (RunDialog(hwnd_, d) != IDOK) break;
                std::wstring base = RemoteBase(g.servers[(size_t)row_].url);
                g.servers.erase(g.servers.begin() + row_);
                Forget(base);
                grid_.SetRows((int)g.servers.size(), true);
                Load(g.servers.empty() ? -1 : grid_.cursor());
                changed_();
                break;
            }
            case V_BROWSE: {
                wchar_t file[1024] = L"";
                OPENFILENAMEW o{};
                o.lStructSize = sizeof o;
                o.hwndOwner = hwnd_;
                o.lpstrFile = file;
                o.nMaxFile = 1024;
                o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
                if (GetOpenFileNameW(&o)) SetWindowTextW(key_, file);
                break;
            }
        }
    }
    void Edited(int) override { ShowHint(); }

    std::function<void(const std::wstring&)> connect_;
    std::function<void()> changed_;
    int row_ = -1, kind_ = 0;
    HWND l_[8], kindB_, host_, port_, user_, password_, folder_, name_, key_, browse_, go_, save_, new_, delete_;
    Check keep_;
};

}  // namespace

void OpenServers(std::function<void(const std::wstring&)> connect, std::function<void()> changed) {
    if (shown) return shown->Front();
    new ServersWindow(std::move(connect), std::move(changed));
}

}  // namespace ui
