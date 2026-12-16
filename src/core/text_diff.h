#pragma once
#include <atomic>
#include <string>
#include <vector>

#include "core/text_file.h"

namespace core {

struct DiffOptions { bool ignoreSpace = false, ignoreCase = false; };

// One line of a side-by-side view. left, right: line numbers from 0; -1: nothing on this side.
struct DiffRow {
    int left = -1, right = -1;
    bool same = false;
};
// Every line of both sides appears once and in order. Empty when cancelled.
std::vector<DiffRow> DiffLines(const std::vector<std::wstring>& a, const std::vector<std::wstring>& b, DiffOptions o,
                               const std::atomic<bool>& cancel);

struct Span { int from, to; };
// The parts of two lines that differ, by whole words.
void DiffWords(const std::wstring& a, const std::wstring& b, DiffOptions o, std::vector<Span>& left, std::vector<Span>& right);

struct TextSide {
    std::vector<std::wstring> lines;
    Encoding enc = Encoding::Utf8;
    unsigned long long size = 0;
    bool hwp = false;
    std::wstring problem;  // why there are no lines, for the user
};
struct TextComparison {
    TextSide left, right;
    std::vector<DiffRow> rows;
    bool compared = false;      // rows are valid
    int bytes = -1;             // 1: the files are the same byte for byte, 0: not, -1: could not be read
    unsigned long long at = 0;  // the first byte that differs
};
// Text, or the text of Hangul documents. Other files are only compared byte for byte. Blocking.
constexpr unsigned long long kMaxDiffSize = 64ull << 20;
TextComparison CompareTexts(const std::wstring& left, const std::wstring& right, DiffOptions o, const std::atomic<bool>& cancel);

}  // namespace core
