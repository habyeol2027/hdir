#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace core {

struct RenameRule {
    // [N] name, [N2-5] a part of it, [C] counter, [D] date, [T] time, [P] name of the folder,
    // [E] extension (only in ext)
    std::wstring name = L"[N]", ext = L"[E]";
    std::wstring find, replace;  // applied to the finished name, without the extension
    bool regex = false;
    enum Case { Keep, Lower, Upper, Title } letters = Keep;
    int start = 1, step = 1, digits = 1;
};
struct RenameItemIn {
    std::wstring name;
    bool dir = false;
    FILETIME mtime{};
};
struct RenameItemOut {
    std::wstring name;     // the new name
    std::wstring problem;  // why it cannot be used, or empty
    bool changed = false;
};
struct RenamePreview {
    std::vector<RenameItemOut> items;
    std::wstring problem;  // with the rule itself, such as a broken regular expression
    int changed = 0, bad = 0;
};

// present: every name in the folder, so that clashes are found before anything is renamed.
RenamePreview PreviewRename(const std::vector<RenameItemIn>& items, const RenameRule& rule, const std::wstring& folderName,
                            const std::vector<std::wstring>& present);

}  // namespace core
