#pragma once
#include "core/dir_listing.h"

namespace core {

// The computers of the network for kNetwork, or the shared folders of "\\server". ListDirectory calls it for these
// places. It can take many seconds. Shares that Windows makes for itself, such as C$, count as hidden ones.
ListResult ListNetwork(const std::wstring& place, ListOptions opt, const std::atomic<bool>* cancel = nullptr);

bool NeedsSignIn(DWORD error);  // the computer wants another name or password

}  // namespace core
