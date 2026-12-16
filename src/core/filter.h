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

}  // namespace core
