#pragma once
#include <string>
#include <vector>

namespace core {

// Quick filter for names. Words separated by spaces must all match, in any order.
//   text    part of the name, ignoring case
//   * ?     wildcards for the whole name: *.txt
//   ㅎㄱ    initial consonants: finds 한글
// A syllable still being typed matches too: "하" finds "한글".
class NameFilter {
public:
    explicit NameFilter(const std::wstring& query);
    bool empty() const { return words_.empty(); }
    bool Match(const std::wstring& name) const;

private:
    std::vector<std::wstring> words_;
};

// Picks names to select. Unlike the quick filter it takes the letters literally, as a file
// chosen by accident could be deleted.
//   *.jpg;*.png   several patterns, separated by semicolons
//   report        without * and ?: part of the name
//   *.* | *.bak   everything except what follows the bar
class NamePattern {
public:
    explicit NamePattern(const std::wstring& query);
    bool empty() const { return take_.empty() && leave_.empty(); }
    bool Match(const std::wstring& name) const;

private:
    std::vector<std::wstring> take_, leave_;
};

}  // namespace core
