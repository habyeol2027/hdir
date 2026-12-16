#pragma once
#include <string>

namespace core {

bool IsHwpName(const std::wstring& path);  // .hwp or .hwpx

struct DocumentText {
    std::string text;    // UTF-8, one paragraph per line; table cells are separated by " | "
    std::wstring error;  // a sentence for the user, when there is no text
    std::wstring note;
};
// The text of a Hangul document. Blocking.
DocumentText ReadHwp(const std::wstring& path);

}  // namespace core
