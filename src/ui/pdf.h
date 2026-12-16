#pragma once
#include <windows.h>
#include <objidl.h>

#include <memory>
#include <string>
#include <vector>

namespace ui {

struct PageSize { float w, h; };  // in 96-DPI pixels

// Draws PDF pages with the renderer that is part of Windows. The Windows libraries are loaded
// on first use, so they cost nothing at startup. All calls must come from one worker thread
// that has joined the multithreaded apartment.
class Pdf {
public:
    Pdf();
    ~Pdf();
    std::wstring Open(const std::wstring& path, std::vector<PageSize>& pages);  // "" or a sentence for the user
    IStream* Render(int page, int width);  // a BMP file to be released by the caller, or nullptr

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace ui
