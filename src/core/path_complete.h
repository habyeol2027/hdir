#pragma once
#include <string>
#include <vector>

namespace core {

// Tab in the path bar, as in cmd: the word before the caret becomes the names in its folder that start with it,
// one after another.
struct CompletionWord {
    size_t start = 0;  // where the word begins; it ends at the caret
    std::wstring dir, prefix;  // "2024\", "C:\" or "" as typed, without quotes; and the start of the name
};
// A word ends at a space outside quotes: in "notepad a", the word is "a".
CompletionWord WordAt(const std::wstring& text, size_t caret);

// The names that start with prefix, case ignored, in the order of cmd: by their characters, so that
// "a (2).txt" comes before "a.txt".
std::vector<std::wstring> Matches(std::vector<std::wstring> names, const std::wstring& prefix);

// What takes the place of the word: in quotes when it has a space or a sign that cmd would take apart.
std::wstring CompletedWord(const std::wstring& dir, const std::wstring& name);

}  // namespace core
