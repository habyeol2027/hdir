#pragma once
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "core/compare.h"
#include "core/multi_rename.h"

namespace ui {

// reveal: show this file or folder in the active panel.
// name: search for it at once, unless it is empty.
void OpenSearch(const std::wstring& folder, std::function<void(const std::wstring&)> reveal, const std::wstring& name = L"");

using RenameList = std::vector<std::pair<std::wstring, std::wstring>>;
void OpenMultiRename(const std::wstring& dir, std::vector<core::RenameItemIn> items, std::vector<std::wstring> present,
                     std::function<void(const std::wstring& dir, const RenameList&)> run);

// run starts the job and calls its second argument when it has ended.
void OpenCompare(const std::wstring& left, const std::wstring& right,
                 std::function<void(const std::vector<core::SyncOp>&, std::function<void()>)> run);

void OpenUsage(const std::wstring& folder, std::function<void(const std::wstring&)> reveal);

}  // namespace ui
