#pragma once
#include <deque>
#include <functional>
#include <memory>
#include <string>

#include "core/file_ops.h"
#include "ui/app.h"

namespace ui {

// Both are sent by worker threads to the main window, which passes them on to JobQueue.
constexpr UINT WM_APP_ASK = WM_APP + 2, WM_APP_JOB_DONE = WM_APP + 3;

struct Job {
    std::wstring verb;  // such as "Copy", in the language of the user
    std::function<core::OpResult(core::Hooks&, core::Progress&)> run;  // worker thread
    std::function<void(const core::OpResult&)> done;                   // UI thread
    HWND owner = nullptr;  // the window its questions belong to, when not the main one
};

// Runs file operations one after another in the background.
class JobQueue {
public:
    void Init(HWND main) { main_ = main; }
    void Add(Job j);
    void Quick(Job j);  // at once, beside the queue: rename and new folder
    void CancelAll();

    bool busy() const { return current_ != nullptr; }
    std::wstring Status() const;
    double Fraction() const;  // 0..1

    void OnAsk(LPARAM l);
    void OnDone(LPARAM l);

private:
    struct Running {
        Job job;
        core::Progress progress;
        core::OpResult result;
        bool quick = false;
        ULONGLONG started = 0;
    };
    void Launch(std::shared_ptr<Running> r);

    HWND main_ = nullptr;
    std::deque<Job> waiting_;
    std::shared_ptr<Running> current_;
};

}  // namespace ui
