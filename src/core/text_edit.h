#pragma once
#include <string>
#include <vector>

#include "core/text_diff.h"

namespace core {

// Changes the two texts of a comparison, in memory, and keeps its rows right. Every change can be undone.
class TextEdits {
public:
    struct Pos {
        int line = 0, col = 0;
        bool operator==(const Pos&) const = default;
        bool operator<(const Pos& o) const { return line != o.line ? line < o.line : col < o.col; }
    };

    explicit TextEdits(TextComparison& c) : c_(c) {}
    void Reset(DiffOptions o);          // for a new comparison
    void SetOptions(DiffOptions o);     // compares the lines as they are now once more

    static bool CanEdit(const TextSide& s) { return s.problem.empty() && !s.hwp; }
    // Puts text, which may have several lines, in place of what is between two positions. Returns its end.
    Pos Replace(int side, Pos from, Pos to, const std::wstring& text);
    // Makes the other side the same in the rows from first to before last; what only that side has goes. false: nothing to do.
    bool CopyRows(int first, int last, bool toRight);
    // Takes away the lines that one side has in the rows from first to before last, equal ones too. false: it has none.
    bool RemoveRows(int first, int last, int side);

    bool Undo(int& side, Pos& caret) { return Walk(true, side, caret); }
    bool Redo(int& side, Pos& caret) { return Walk(false, side, caret); }
    bool CanUndo() const { return done_ > 0; }
    bool CanRedo() const { return done_ < steps_.size(); }
    bool Touched() const { return !steps_.empty(); }
    bool Changed(int side) const { return Last(side) != saved_[side]; }  // since it was read or saved
    void Saved(int side) { saved_[side] = Last(side); }

private:
    struct Line { std::wstring text; LineSource source; };
    struct Step {
        unsigned id;
        int side, at;
        std::vector<Line> before, after;
        Pos from, to;      // the caret before and after
        bool typed;
    };
    TextSide& Side(int side) { return side ? c_.right : c_.left; }
    std::vector<Line> Lines(int side, int at, int n);
    void Put(int side, int at, size_t n, const std::vector<Line>& with);
    void Do(Step s);
    bool Walk(bool back, int& side, Pos& caret);
    unsigned Last(int side) const;

    TextComparison& c_;
    DiffOptions opt_;
    std::vector<Step> steps_;
    size_t done_ = 0;
    unsigned ids_ = 0, saved_[2] = {0, 0};
};

// What the file is to contain. Lines that were not changed are the very bytes they were. lost: the first line
// with characters that the encoding does not have, or -1.
std::string TextBytes(const TextSide& s, int& lost);

struct SaveResult {
    DWORD error = 0;
    int lost = -1;           // see TextBytes: nothing was written
    bool changed = false;    // another program has changed the file since it was read: nothing was written
    bool ok() const { return !error && lost < 0 && !changed; }
};
SaveResult SaveText(const std::wstring& path, TextSide& s, bool force);  // force: also over the changes of others

}  // namespace core
