#include "core/text_edit.h"

#include <algorithm>

#include "core/path_util.h"

namespace core {

static const std::atomic<bool> kNever{false};

static int& Of(DiffRow& r, int side) { return side ? r.right : r.left; }

void TextEdits::Reset(DiffOptions o) {
    opt_ = o;
    steps_.clear();
    done_ = 0;
    ids_ = saved_[0] = saved_[1] = 0;
}

void TextEdits::SetOptions(DiffOptions o) {
    opt_ = o;
    c_.rows = DiffLines(c_.left.lines, c_.right.lines, o, kNever);
}

unsigned TextEdits::Last(int side) const {
    for (size_t i = done_; i-- > 0;) if (steps_[i].side == side) return steps_[i].id;
    return 0;
}

std::vector<TextEdits::Line> TextEdits::Lines(int side, int at, int n) {
    std::vector<Line> v;
    for (int i = at; i < at + n; ++i) v.push_back({Side(side).lines[i], Side(side).source[i]});
    return v;
}

void TextEdits::Put(int side, int at, size_t n, const std::vector<Line>& with) {
    auto& rows = c_.rows;
    // The rows concerned, with the differences next to them: these are compared anew.
    int r0 = 0, r1;
    if (n || at) {
        const int line = n ? at : at - 1;
        while (Of(rows[r0], side) != line) ++r0;
        if (!n) ++r0;
    }
    r1 = r0;
    if (n) { while (Of(rows[r1], side) != at + (int)n - 1) ++r1; ++r1; }
    while (r0 > 0 && !rows[r0 - 1].same) --r0;
    while (r1 < (int)rows.size() && !rows[r1].same) ++r1;
    // Around them is a row that both sides have, or the end.
    int from[2], to[2];
    for (int k = 0; k < 2; ++k) {
        from[k] = r0 ? Of(rows[r0 - 1], k) + 1 : 0;
        to[k] = r1 < (int)rows.size() ? Of(rows[r1], k) : (int)Side(k).lines.size();
    }
    TextSide& s = Side(side);
    const int more = (int)with.size() - (int)n;
    s.lines.erase(s.lines.begin() + at, s.lines.begin() + at + n);
    s.source.erase(s.source.begin() + at, s.source.begin() + at + n);
    std::vector<std::wstring> texts;
    std::vector<LineSource> sources;
    for (auto& l : with) { texts.push_back(l.text); sources.push_back(l.source); }
    s.lines.insert(s.lines.begin() + at, texts.begin(), texts.end());
    s.source.insert(s.source.begin() + at, sources.begin(), sources.end());
    to[side] += more;
    auto part = [&](int k) { auto& v = Side(k).lines; return std::vector<std::wstring>(v.begin() + from[k], v.begin() + to[k]); };
    auto now = DiffLines(part(0), part(1), opt_, kNever);
    for (auto& r : now) {
        if (r.left >= 0) r.left += from[0];
        if (r.right >= 0) r.right += from[1];
    }
    if (more) for (size_t i = r1; i < rows.size(); ++i) if (int& x = Of(rows[i], side); x >= 0) x += more;
    rows.erase(rows.begin() + r0, rows.begin() + r1);
    rows.insert(rows.begin() + r0, now.begin(), now.end());
    c_.bytes = -1;  // not known any more
}

void TextEdits::Do(Step s) {
    steps_.resize(done_);
    Put(s.side, s.at, s.before.size(), s.after);
    Step* p = steps_.empty() ? nullptr : &steps_.back();
    // Typing goes on: one step for a word.
    if (s.typed && p && p->typed && p->side == s.side && p->to == s.from && p->at == s.at && p->id != saved_[s.side] && p->after.size() == 1 && s.after.size() == 1) {
        p->after = std::move(s.after);
        p->to = s.to;
        return;
    }
    s.id = ++ids_;
    steps_.push_back(std::move(s));
    done_ = steps_.size();
}

TextEdits::Pos TextEdits::Replace(int side, Pos from, Pos to, const std::wstring& text) {
    if (to < from) std::swap(from, to);
    TextSide& s = Side(side);
    Step st{0, side, from.line, {}, {}, to, {}, false};
    if (!s.lines.empty()) st.before = Lines(side, from.line, to.line - from.line + 1);
    const std::wstring head = st.before.empty() ? L"" : st.before.front().text.substr(0, from.col),
                       tail = st.before.empty() ? L"" : st.before.back().text.substr(to.col);
    std::vector<std::wstring> parts(1);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') continue;
        if (text[i] == L'\r' || text[i] == L'\n') parts.emplace_back();
        else parts.back() += text[i];
    }
    const int k = (int)parts.size();
    st.to = {from.line + k - 1, (int)parts.back().size() + (k == 1 ? from.col : 0)};
    parts.front() = head + parts.front();
    parts.back() += tail;
    for (int i = 0; i < k; ++i) {
        Line l{std::move(parts[i]), {}};
        l.source.end = i + 1 < k ? s.eol : st.before.empty() ? LineEnd::None : st.before.back().source.end;
        for (const Line* old : {i ? nullptr : st.before.data(), i + 1 < k ? nullptr : st.before.data() + st.before.size() - 1})
            if (old && !st.before.empty() && old->text == l.text) { l.source.from = old->source.from; l.source.size = old->source.size; }
        st.after.push_back(std::move(l));
    }
    const Pos end = st.to;
    st.typed = from == to && text.size() == 1 && k == 1 && text[0] != L' ' && text[0] != L'\t';
    Do(std::move(st));
    return end;
}

bool TextEdits::CopyRows(int first, int last, bool toRight) {
    const int to = toRight;
    const auto& rows = c_.rows;
    last = std::min(last, (int)rows.size());
    while (first < last && rows[first].same) ++first;
    while (last > first && rows[last - 1].same) --last;
    if (first >= last) return false;
    // One change for all of them, with the equal lines between: many single ones would take long.
    Step st{0, to, 0, {}, {}, {}, {}, false};
    for (int i = first; i-- > 0;) if (int x = to ? rows[i].right : rows[i].left; x >= 0) { st.at = x + 1; break; }
    for (int i = first; i < last; ++i) {
        const int x = toRight ? rows[i].left : rows[i].right, y = toRight ? rows[i].right : rows[i].left;
        if (y >= 0) st.before.push_back({Side(to).lines[y], Side(to).source[y]});
        if (rows[i].same) { st.after.push_back(st.before.back()); continue; }
        if (x < 0) continue;
        Line l{Side(!to).lines[x], {}};
        const LineEnd e = Side(!to).source[x].end;
        l.source.end = y >= 0 ? Side(to).source[y].end : e == LineEnd::None || e == LineEnd::Piece ? e : Side(to).eol;
        st.after.push_back(std::move(l));
    }
    st.from = st.to = {st.at, 0};
    Do(std::move(st));
    return true;
}

bool TextEdits::RemoveRows(int first, int last, int side) {
    const auto& rows = c_.rows;
    last = std::min(last, (int)rows.size());
    Step st{0, side, -1, {}, {}, {}, {}, false};
    for (int i = std::max(0, first); i < last; ++i)
        if (const int y = side ? rows[i].right : rows[i].left; y >= 0) {
            if (st.at < 0) st.at = y;
            st.before.push_back({Side(side).lines[y], Side(side).source[y]});
        }
    if (st.at < 0) return false;
    st.from = st.to = {st.at, 0};
    Do(std::move(st));
    return true;
}

bool TextEdits::Walk(bool back, int& side, Pos& caret) {
    if (back ? !done_ : done_ == steps_.size()) return false;
    const Step& s = steps_[back ? --done_ : done_++];
    Put(s.side, s.at, (back ? s.after : s.before).size(), back ? s.before : s.after);
    side = s.side;
    caret = back ? s.from : s.to;
    return true;
}

static bool Encode(const std::wstring& t, Encoding e, std::string& out) {
    if (e == Encoding::Utf16LE || e == Encoding::Utf16BE) {
        for (wchar_t c : t) {
            const char lo = (char)(c & 0xFF), hi = (char)(c >> 8);
            out += e == Encoding::Utf16LE ? lo : hi;
            out += e == Encoding::Utf16LE ? hi : lo;
        }
        return true;
    }
    if (t.empty()) return true;
    const bool ansi = e == Encoding::Cp949;
    const UINT cp = ansi ? 949 : CP_UTF8;
    const DWORD flags = ansi ? WC_NO_BEST_FIT_CHARS : 0;  // an accent must not go silently
    const int n = WideCharToMultiByte(cp, flags, t.data(), (int)t.size(), nullptr, 0, nullptr, nullptr);
    const size_t at = out.size();
    out.resize(at + n);
    BOOL lost = FALSE;
    WideCharToMultiByte(cp, flags, t.data(), (int)t.size(), out.data() + at, n, nullptr, ansi ? &lost : nullptr);
    return !lost;
}

std::string TextBytes(const TextSide& s, int& lost) {
    lost = -1;
    const bool sameEnc = s.enc == s.readAs;
    std::string out = sameEnc ? s.raw.substr(0, s.bom) : std::string();
    for (size_t i = 0; i < s.lines.size(); ++i) {
        const LineSource& q = s.source[i];
        if (sameEnc && q.from != LineSource::kNew) out.append(s.raw, q.from, q.size);
        else if (!Encode(s.lines[i], s.enc, out)) { lost = (int)i; return {}; }
        LineEnd e = q.end;
        if (e == LineEnd::None && i + 1 < s.lines.size()) e = s.eol;  // it was the last one
        Encode(e == LineEnd::Lf ? L"\n" : e == LineEnd::CrLf ? L"\r\n" : e == LineEnd::Cr ? L"\r" : L"", s.enc, out);
    }
    return out;
}

SaveResult SaveText(const std::wstring& path, TextSide& s, bool force) {
    SaveResult r;
    const std::string data = TextBytes(s, r.lost);
    if (r.lost >= 0) return r;
    const FileInfo now = Stat(path);
    if (!force && (!now.exists() || now.size != s.stamp.size || CompareFileTime(&now.mtime, &s.stamp.mtime))) { r.changed = true; return r; }
    std::wstring to = ToApiPath(path);
    if (now.exists()) {
        if (now.attr & FILE_ATTRIBUTE_READONLY) { r.error = ERROR_ACCESS_DENIED; return r; }
        // Through a link to the file itself, or else the link would become a file.
        HANDLE h = CreateFileW(to.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            std::wstring real(32768, L'\0');
            const DWORD n = GetFinalPathNameByHandleW(h, real.data(), (DWORD)real.size(), 0);
            if (n && n < real.size()) to = real.substr(0, n);
            CloseHandle(h);
        }
    }
    // Written beside it and then put in its place, so that there is always a whole file.
    const std::wstring tmp = to + L".hdir" + std::to_wstring(GetCurrentProcessId()) + L"~";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { r.error = GetLastError(); return r; }
    for (size_t at = 0; at < data.size() && !r.error;) {
        DWORD n = 0;
        if (!WriteFile(h, data.data() + at, (DWORD)std::min<size_t>(data.size() - at, 1 << 24), &n, nullptr) || !n) r.error = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
        at += n;
    }
    if (!r.error && !FlushFileBuffers(h)) r.error = GetLastError();
    CloseHandle(h);
    // Keeps what belongs to the old file, such as its permissions.
    if (!r.error && !(now.exists() && ReplaceFileW(to.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr))) {
        const DWORD e = now.exists() ? GetLastError() : 0;
        if (e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED) r.error = e;
        else if (!MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) r.error = GetLastError();
    }
    if (r.error) {
        if (GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES || !now.exists()) DeleteFileW(tmp.c_str());  // never the only copy
        return r;
    }
    s.stamp = Stat(path);
    s.size = data.size();
    return r;
}

}  // namespace core
