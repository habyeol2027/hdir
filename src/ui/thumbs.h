#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "core/dir_listing.h"

namespace ui {

struct Thumb {
    HBITMAP bmp = nullptr;  // 32 bits, premultiplied alpha; null: this file has none
    int w = 0, h = 0;
};
struct ThumbWish {
    std::wstring path;
    const core::Entry* e;
};

// Small pictures of files, made by Windows as for Explorer: photos, videos, PDF and whatever else has a
// handler installed. They are read in the background, at most four at a time.
// Call this from the UI thread with all that owner shows now; what it no longer shows is not read any more.
// null: not there yet, in which case owner gets WM_THUMB later. The pointers hold until the next call.
constexpr UINT WM_THUMB = WM_APP + 21;
std::vector<const Thumb*> WantThumbs(HWND owner, const std::vector<ThumbWish>& wishes, int px);
void RetryThumbs();  // forgets the files that had none
size_t ThumbBytes(); // held in memory

}  // namespace ui
