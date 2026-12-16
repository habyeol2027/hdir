#pragma once
#include <string>
#include <vector>

namespace core {

enum class Tint : unsigned char { None, Keyword, String, Comment, Number };
struct Language;

const Language* LanguageFor(const std::wstring& fileName);  // nullptr: plain text

// Colours one line. state carries open comments and strings from line to line; it starts at 0.
std::vector<Tint> Highlight(const Language& l, const std::wstring& line, int& state);

}  // namespace core
