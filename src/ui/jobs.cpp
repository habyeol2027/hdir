#include "ui/jobs.h"

#include <objbase.h>

#include <algorithm>
#include <thread>

#include "core/path_util.h"
#include "core/zip.h"
#include "ui/dialog.h"

namespace ui {
using namespace core;

namespace {
struct Question {
    HWND owner;
    const Conflict* conflict = nullptr;
    const std::wstring* path = nullptr;
    std::wstring* password = nullptr;  // asked for, with path
    bool wrong = false;
    DWORD err = 0;
    Answer answer;
};
enum { B_OVERWRITE = 100, B_KEEP, B_SKIP, B_RETRY };
}  // namespace

void JobQueue::Launch(std::shared_ptr<Running> r) {
    r->started = GetTickCount64();
    HWND main = main_, owner = r->job.owner ? r->job.owner : main_;
    std::thread([r, main, owner] {
        HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        Hooks h;
        h.owner = owner;
        // If the window is gone, SendMessage fails and the default answer is Cancel.
        h.conflict = [main, owner](const Conflict& c) {
            Question q;
            q.owner = owner;
            q.conflict = &c;
            SendMessageW(main, WM_APP_ASK, 0, (LPARAM)&q);
            return q.answer;
        };
        h.error = [main, owner](const std::wstring& path, DWORD err) {
            Question q;
            q.owner = owner;
            q.path = &path;
            q.err = err;
            SendMessageW(main, WM_APP_ASK, 0, (LPARAM)&q);
            return q.answer;
        };
        h.password = [main, owner](const std::wstring& path, bool wrong, std::wstring& password) {
            Question q;
            q.owner = owner;
            q.path = &path;
            q.password = &password;
            q.wrong = wrong;
            SendMessageW(main, WM_APP_ASK, 0, (LPARAM)&q);
            return q.answer.choice;
        };
        r->result = r->job.run(h, r->progress);
        if (SUCCEEDED(com)) CoUninitialize();
        auto* p = new std::shared_ptr<Running>(r);
        if (!PostMessageW(main, WM_APP_JOB_DONE, 0, (LPARAM)p)) delete p;
    }).detach();
}

void JobQueue::Add(Job j) {
    if (current_) {
        waiting_.push_back(std::move(j));
        return;
    }
    current_ = std::make_shared<Running>();
    current_->job = std::move(j);
    Launch(current_);
}

void JobQueue::Quick(Job j) {
    auto r = std::make_shared<Running>();
    r->job = std::move(j);
    r->quick = true;
    Launch(r);
}

void JobQueue::CancelAll() {
    // Some callers wait for the end of their job, so those that never ran are reported too.
    std::deque<Job> dropped = std::move(waiting_);
    waiting_.clear();
    for (auto& j : dropped) {
        OpResult r;
        r.cancelled = true;
        j.done(r);
    }
    if (current_) current_->progress.cancel = true;
}

void JobQueue::OnDone(LPARAM l) {
    std::unique_ptr<std::shared_ptr<Running>> p((std::shared_ptr<Running>*)l);
    std::shared_ptr<Running> r = *p;
    if (!r->quick) {
        current_.reset();
        if (!waiting_.empty()) {
            Job next = std::move(waiting_.front());
            waiting_.pop_front();
            Add(std::move(next));
        }
    }
    r->job.done(r->result);
}

double JobQueue::Fraction() const {
    if (!current_) return 0;
    auto& p = current_->progress;
    double total = (double)p.totalBytes, f;
    if (total > 0) f = (double)p.bytes / total;
    else f = p.totalItems ? (double)p.items / p.totalItems : 0;
    return std::clamp(f, 0.0, 1.0);
}

std::wstring JobQueue::Status() const {
    if (!current_) return L"";
    auto& p = current_->progress;
    if (p.cancel) return L"취소하는 중…";
    std::wstring s = current_->job.verb + L" " + std::to_wstring((int)(Fraction() * 100)) + L"%";
    double sec = (double)(GetTickCount64() - current_->started) / 1000;
    if (p.bytes > 0 && sec > 0.5) s += L" · " + FormatSize((unsigned long long)((double)p.bytes / sec)) + L"/s";
    s += L" · " + p.Current();
    if (!waiting_.empty()) s += L" · 대기 " + std::to_wstring(waiting_.size());
    return s;
}

static std::wstring Describe(const FileInfo& i) {
    FILETIME l;
    SYSTEMTIME t{};
    FileTimeToLocalFileTime(&i.mtime, &l);
    FileTimeToSystemTime(&l, &t);
    wchar_t b[40];
    swprintf(b, 40, L"%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return (i.isDir() ? std::wstring(L"폴더") : FormatSize(i.size)) + L", " + b;
}

void JobQueue::OnAsk(LPARAM l) {
    auto& q = *(Question*)l;
    Dialog d;
    HWND owner = IsWindow(q.owner) ? q.owner : main_;
    if (q.password) {
        std::wstring zip, inner;
        SplitArchive(*q.path, zip, inner);
        d.title = L"암호 입력";
        d.text = LeafName(zip) + L"\n암호가 걸린 파일입니다: " + inner;
        d.hasInput = d.secret = true;
        if (q.wrong) d.problem = L"암호가 맞지 않습니다. 다시 입력하세요.";
        d.validate = [](const std::wstring& s) { return s.empty() ? L"암호를 입력하세요." : L""; };
        d.buttons = {{IDOK, L"확인"}, {B_SKIP, L"건너뛰기"}, {IDCANCEL, L"취소"}};
        int id = RunDialog(owner, d);
        *q.password = d.input;
        q.answer.choice = id == IDOK ? Choice::Retry : id == B_SKIP ? Choice::Skip : Choice::Cancel;
        return;
    }
    if (q.conflict) {
        const Conflict& c = *q.conflict;
        int newer = CompareFileTime(&c.from.mtime, &c.to.mtime);
        d.title = L"같은 이름이 있습니다";
        d.text = LeafName(c.dst) + L"\n" + ParentPath(c.dst) + L"\n\n새 항목:   " + Describe(c.from) + (newer > 0 ? L"  (더 최신)" : L"") +
                 L"\n기존 항목: " + Describe(c.to) + (newer < 0 ? L"  (더 최신)" : L"");
        if (c.canOverwrite) d.buttons.push_back({B_OVERWRITE, L"덮어쓰기"});
        d.buttons.push_back({B_KEEP, L"둘 다 유지"});
        d.buttons.push_back({B_SKIP, L"건너뛰기"});
        d.buttons.push_back({IDCANCEL, L"취소"});
        d.defaultId = B_SKIP;  // Enter must not overwrite anything
    } else {
        d.title = L"문제가 생겼습니다";
        d.text = *q.path + L"\n\n" + ErrorText(q.err);
        d.buttons = {{B_RETRY, L"다시 시도"}, {B_SKIP, L"건너뛰기"}, {IDCANCEL, L"취소"}};
        d.defaultId = B_RETRY;
    }
    d.check = q.conflict ? L"남은 항목에도 모두 적용" : L"남은 오류는 모두 건너뛰기";
    int id = RunDialog(owner, d);
    q.answer.all = d.checked;
    switch (id) {
        case B_OVERWRITE: q.answer.choice = Choice::Overwrite; break;
        case B_KEEP: q.answer.choice = Choice::KeepBoth; break;
        case B_SKIP: q.answer.choice = Choice::Skip; break;
        case B_RETRY: q.answer.choice = Choice::Retry; break;
        default: q.answer.choice = Choice::Cancel; break;
    }
}

}  // namespace ui
