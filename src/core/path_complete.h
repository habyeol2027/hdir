#pragma once
#include <string>
#include <vector>

#include "core/dir_listing.h"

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

// For the list below a field that holds a single path: "C:\temp\a" is the folder "C:\temp\" and the start "a" of a name.
// dir is empty when there is no folder to look in yet: "C:", a name alone, "\\server\" or a place on a server.
struct TypedPath { std::wstring dir, prefix; };
TypedPath SplitTypedPath(std::wstring text);

// Those whose names start with prefix, case ignored, in the order they have; not "..".
std::vector<Entry> StartingWith(const std::vector<Entry>& entries, const std::wstring& prefix);

}  // namespace core
