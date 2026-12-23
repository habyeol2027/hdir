#include "core/icon_art.h"

#include <algorithm>
#include <cmath>

namespace core {
namespace {

// On a grid of 20 by 20, later ones over earlier ones.
enum Kind {
    Box,    // left, top, right, bottom, corner radius
    Frame,  // the same, and the width of its line, which lies inside
    Disc,   // x, y, radius
    Ring,   // x, y, radius to the middle of the line, width
    Half,   // the right half of a ring
    Wedge,  // the upper right quarter of a disc
    Line,   // from x, y to x, y, width; with round ends
    Tri,    // three points
    Lens,   // x, y, half the width, half the height: the outline of an eye
    Star    // x, y, radius
};
struct Shape { Kind kind; uint32_t color; float v[6]; };
using Shapes = std::vector<Shape>;

// Chosen to stand out from both the light and the dark background.
constexpr uint32_t kBlue = 0x2B88D8, kSky = 0xA6D5FA, kYellow = 0xFFCB45, kAmber = 0xE5A01B, kGreen = 0x2EA650, kRed = 0xE0504A,
                   kPurple = 0x8A63D2, kOrange = 0xF28030, kTeal = 0x17A2A2, kGray = 0x84909C, kSilver = 0xC3CBD3, kInk = 0x2B3440,
                   kWhite = 0xFFFFFF, kGit = 0xF05133, kNavy = 0x1F6FB5, kBrown = 0xA86E00;

Shapes operator+(Shapes a, const Shapes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Shapes Folder() {
    return {{Box, kAmber, {1, 3, 9, 9, 1.5f}}, {Box, kAmber, {1, 5, 19, 15, 1.5f}}, {Box, kYellow, {1, 7, 19, 17, 1.5f}}};
}
Shapes SmallFolder(float x, float y, uint32_t back, uint32_t front) {
    return {{Box, back, {x, y, x + 7.25f, y + 6.25f, 1.2f}}, {Box, back, {x, y + 1.875f, x + 14.5f, y + 11.5f, 1.2f}}, {Box, front, {x, y + 4, x + 14.5f, y + 12.5f, 1.2f}}};
}
Shapes Paper(float x, float y, float r, float b, uint32_t edge = kBlue, uint32_t fill = kWhite) {
    return {{Box, edge, {x, y, r, b, 1.5f}}, {Box, fill, {x + 1, y + 1, r - 1, b - 1, 0.6f}}};
}
Shapes Rows(float x, float y, float step, uint32_t c) {  // three lines of text on a page
    Shapes v;
    for (int i = 0; i < 3; ++i) v.push_back({Line, c, {x, y + step * i, x + 5.6f, y + step * i, 1.4f}});
    return v;
}
Shapes Window(uint32_t c) {
    return {{Box, c, {1, 3, 19, 17, 2}}, {Box, kWhite, {2, 6, 18, 16, 1}}};
}
Shapes Plus() {
    return {{Disc, kGreen, {15, 15, 4.5f}}, {Line, kWhite, {12.8f, 15, 17.2f, 15, 1.4f}}, {Line, kWhite, {15, 12.8f, 15, 17.2f, 1.4f}}};
}
Shapes Zipper() {
    Shapes v;
    for (int i = 0; i < 5; ++i) v.push_back({Box, kInk, {i % 2 ? 7.f : 5.f, 7.f + 2 * i, i % 2 ? 9.f : 7.f, 9.f + 2 * i, 0}});
    return v;
}
Shapes Tick(float y, bool on) {  // a row of a list with a box to tick
    Shapes v = {{Line, kGray, {10, y + 3, 18, y + 3, 1.8f}}};
    if (!on) return v + Shapes{{Frame, kGray, {1, y, 7, y + 6, 1.2f, 1.2f}}};
    return v + Shapes{{Box, kBlue, {1, y, 7, y + 6, 1.2f}}, {Line, kWhite, {2.6f, y + 3.1f, 3.6f, y + 4.2f, 1.1f}}, {Line, kWhite, {3.6f, y + 4.2f, 5.5f, y + 1.9f, 1.1f}}};
}
Shapes LetterA(float x, float y, float w, float h, uint32_t c, float t) {
    return {{Line, c, {x, y + h, x + w / 2, y, t}}, {Line, c, {x + w / 2, y, x + w, y + h, t}}, {Line, c, {x + w * 0.2f, y + h * 0.66f, x + w * 0.8f, y + h * 0.66f, t}}};
}

Shapes ShapesOf(const std::wstring& n) {
    if (n == L"folder") return Folder();
    if (n == L"document") return Paper(3, 1, 17, 19) + Shapes{{Line, kSilver, {6, 6, 14, 6, 1.4f}}, {Line, kSilver, {6, 10, 14, 10, 1.4f}}, {Line, kSilver, {6, 14, 11, 14, 1.4f}}};
    if (n == L"program") return Window(kGray) + Shapes{{Box, kBlue, {4, 8, 9, 14, 0.8f}}, {Line, kSilver, {11.5f, 9, 16, 9, 1.4f}}, {Line, kSilver, {11.5f, 12.5f, 16, 12.5f, 1.4f}}};
    if (n == L"search")
        return Paper(2, 1, 14, 17, kGray) + Shapes{{Line, kSilver, {5, 5, 11, 5, 1.4f}}, {Line, kSilver, {5, 8, 8, 8, 1.4f}},
            {Line, kAmber, {14.5f, 14.5f, 18, 18, 2.6f}}, {Disc, kBlue, {12, 12, 5}}, {Disc, kSky, {12, 12, 3.3f}}};
    if (n == L"findpc")  // the whole computer; the glass is orange, to be told from the one above
        return {{Line, kGray, {7, 13, 7, 16.5f, 2}}, {Line, kGray, {4, 17, 9, 17, 2}}, {Box, kBlue, {0.5f, 1.5f, 17.5f, 13.5f, 1.8f}}, {Box, kSky, {2.2f, 3.2f, 15.8f, 11.8f, 0.6f}},
                {Line, kOrange, {15.5f, 14.5f, 18.5f, 17.8f, 2.6f}}, {Disc, kOrange, {12.8f, 11.3f, 4.9f}}, {Disc, kWhite, {12.8f, 11.3f, 3.1f}}};
    if (n == L"quickview")  // a list of files, and the photo chosen there in the other panel
        return {{Box, kBlue, {0.5f, 2, 19.5f, 18, 2}}, {Box, kWhite, {2, 3.5f, 8, 16.5f, 0.6f}}, {Box, kSky, {9.5f, 3.5f, 18, 16.5f, 0.6f}},
                {Line, kSilver, {3.6f, 6.2f, 6.4f, 6.2f, 1.4f}}, {Line, kBlue, {3.6f, 10, 6.4f, 10, 1.6f}}, {Line, kSilver, {3.6f, 13.8f, 6.4f, 13.8f, 1.4f}},
                {Disc, kYellow, {15.8f, 7.1f, 1.36f}}, {Tri, kGreen, {9.5f, 16.5f, 12.56f, 7.4f, 15.8f, 16.5f}}, {Tri, 0x1F8A40, {13.07f, 16.5f, 15.7f, 10.65f, 18, 16.5f}}};
    if (n == L"multirename")
        return Shapes{{Box, kSilver, {4, 2, 19, 11, 1.5f}}} + Paper(1, 6, 16, 17) + LetterA(3.5f, 8.5f, 5, 6, kPurple, 1.5f) +
               Shapes{{Line, kOrange, {12, 8, 12, 15, 1.5f}}, {Line, kOrange, {10.7f, 7.8f, 13.3f, 7.8f, 1.1f}}, {Line, kOrange, {10.7f, 15.2f, 13.3f, 15.2f, 1.1f}}};
    if (n == L"compare")  // two folders of one size, the yellow one in front
        return SmallFolder(0.5f, 1.2f, kNavy, kBlue) + SmallFolder(5, 6, kAmber, kYellow);
    if (n == L"difftext")  // and two pages, in the same colours
        return Paper(1, 0.5f, 12, 14.5f) + Rows(3.7f, 3.7f, 3.7f, kBlue) + Paper(7.5f, 5.5f, 18.5f, 19.5f, kAmber, kYellow) + Rows(10.2f, 9.1f, 3.4f, kBrown);
    if (n == L"checksum")
        return {{Box, kGreen, {3, 2, 17, 11, 1.5f}}, {Lens, kGreen, {10, 10, 7, 9}}, {Tri, kGreen, {3, 10, 17, 10, 10, 19}},
                {Line, kWhite, {6.5f, 9.5f, 9, 12, 2}}, {Line, kWhite, {9, 12, 13.5f, 6.8f, 2}}};
    if (n == L"diskusage") return {{Disc, kBlue, {9, 11, 8}}, {Wedge, kWhite, {9, 11, 8.1f}}, {Wedge, kOrange, {10.5f, 9.5f, 8}}};
    if (n == L"pack") return Folder() + Zipper();
    if (n == L"unpack")
        return Folder() + Zipper() + Shapes{{Disc, kGreen, {14.5f, 14.5f, 5}}, {Line, kWhite, {14.5f, 12.5f, 14.5f, 17, 1.5f}}, {Tri, kWhite, {11.8f, 14, 14.5f, 11, 17.2f, 14}}};
    if (n == L"terminal")
        return {{Box, kGray, {1, 2, 19, 18, 2}}, {Box, kInk, {2, 3, 18, 17, 1.2f}}, {Line, 0x5FD07A, {5, 7, 8, 10, 1.7f}}, {Line, 0x5FD07A, {8, 10, 5, 13, 1.7f}},
                {Line, kWhite, {10, 13.5f, 14.5f, 13.5f, 1.7f}}};
    if (n == L"newfile") return Paper(2, 1, 15, 18) + Shapes{{Line, kSilver, {5, 5.5f, 12, 5.5f, 1.4f}}, {Line, kSilver, {5, 9, 10, 9, 1.4f}}} + Plus();
    if (n == L"newfolder") return Folder() + Plus();
    if (n == L"view")  // a page and an eye; the eye alone is for hidden files
        return Paper(3, 1, 17, 15, kGray) + Shapes{{Line, kSilver, {6, 4.5f, 14, 4.5f, 1.4f}}, {Lens, kBlue, {10, 13.2f, 9.2f, 5.8f}}, {Lens, kWhite, {10, 13.2f, 7.2f, 4.2f}}, {Disc, kBlue, {10, 13.2f, 2.9f}}};
    if (n == L"edit")  // a page and a pencil
        return Paper(2, 1, 15, 18) + Shapes{{Line, kSilver, {5, 5, 11, 5, 1.4f}}, {Line, kSilver, {5, 8.5f, 9, 8.5f, 1.4f}}, {Line, kOrange, {17.2f, 5.2f, 10.2f, 12.8f, 3.6f}},
                                            {Line, kRed, {17.2f, 5.2f, 16.6f, 5.8f, 3.6f}}, {Tri, kInk, {8.6f, 11.8f, 11.2f, 14.2f, 7.4f, 15.6f}}};
    if (n == L"copy")  // from one side to the other, where a page stays
        return Paper(1, 1, 10, 13) + Paper(10, 1, 19, 13) + Shapes{{Line, kGreen, {3, 15.5f, 13, 15.5f, 2.6f}}, {Tri, kGreen, {12.5f, 11, 19, 15.5f, 12.5f, 20}}};
    if (n == L"move")  // and where it is gone
        return Shapes{{Frame, kSilver, {1, 1, 10, 13, 1.5f, 1.2f}}} + Paper(10, 1, 19, 13) + Shapes{{Line, kOrange, {3, 15.5f, 13, 15.5f, 2.6f}}, {Tri, kOrange, {12.5f, 11, 19, 15.5f, 12.5f, 20}}};
    if (n == L"select") return Tick(2, true) + Tick(12, true);
    if (n == L"deselect") return Tick(2, false) + Tick(12, false);
    if (n == L"invert") return Tick(2, true) + Tick(12, false);
    if (n == L"foldersizes") return Folder() + Shapes{{Box, kBlue, {8, 13, 11, 19, 0.5f}}, {Box, kTeal, {12, 10, 15, 19, 0.5f}}, {Box, kPurple, {16, 6, 19, 19, 0.5f}}};
    if (n == L"copypath") return {{Frame, kBlue, {1, 6, 12, 14, 4, 2}}, {Frame, kTeal, {8, 6, 19, 14, 4, 2}}, {Line, kGray, {7, 10, 13, 10, 1.8f}}};
    if (n == L"clipcopy") return Paper(2, 1, 13, 14, kGray) + Paper(6, 5, 18, 19) + Shapes{{Line, kSky, {9, 9, 15, 9, 1.4f}}, {Line, kSky, {9, 12, 15, 12, 1.4f}}, {Line, kSky, {9, 15, 13, 15, 1.4f}}};
    if (n == L"clipcut") return {{Line, kGray, {6, 2, 12.6f, 13, 2}}, {Line, kGray, {14, 2, 7.4f, 13, 2}}, {Ring, kRed, {5.5f, 15, 2.7f, 1.8f}}, {Ring, kRed, {14.5f, 15, 2.7f, 1.8f}}};
    if (n == L"paste")
        return Shapes{{Box, kAmber, {2, 2, 15, 18, 1.5f}}, {Box, kGray, {5, 1, 12, 5, 1}}} + Paper(8, 7, 18, 19) + Shapes{{Line, kSky, {11, 11, 15, 11, 1.4f}}, {Line, kSky, {11, 14, 15, 14, 1.4f}}};
    if (n == L"delete")  // a bin
        return {{Frame, kRed, {7, 0.8f, 13, 5, 1.2f, 1.5f}}, {Box, kRed, {4, 5, 16, 19, 1.8f}}, {Box, kRed, {2, 3.2f, 18, 5.8f, 1}},
                {Line, kWhite, {7.4f, 8.5f, 7.4f, 15.8f, 1.4f}}, {Line, kWhite, {10, 8.5f, 10, 15.8f, 1.4f}}, {Line, kWhite, {12.6f, 8.5f, 12.6f, 15.8f, 1.4f}}};
    if (n == L"undo") return {{Half, kBlue, {12, 11.5f, 5, 2.4f}}, {Line, kBlue, {5, 6.5f, 12, 6.5f, 2.4f}}, {Line, kBlue, {7, 16.5f, 12, 16.5f, 2.4f}}, {Tri, kBlue, {1, 6.5f, 7, 1.5f, 7, 11.5f}}};
    if (n == L"recent") return {{Disc, kTeal, {10, 10, 9}}, {Disc, kWhite, {10, 10, 7}}, {Line, kInk, {10, 5.5f, 10, 10, 1.6f}}, {Line, kRed, {10, 10, 13.5f, 12, 1.6f}}};
    if (n == L"favourites")  // a star and a list: the star alone, in the panels, adds one
        return {{Line, kBlue, {13.4f, 3, 18.8f, 3, 2}}, {Line, kBlue, {17.4f, 10, 18.8f, 10, 2}}, {Line, kBlue, {15.8f, 17, 18.8f, 17, 2}},
                {Star, kAmber, {8.2f, 10.6f, 8.7f}}, {Star, kYellow, {8.2f, 10.6f, 6.6f}}};
    if (n == L"swap")
        return {{Line, kBlue, {2, 6, 13, 6, 2.2f}}, {Tri, kBlue, {12.5f, 1.5f, 19, 6, 12.5f, 10.5f}}, {Line, kOrange, {7, 14, 18, 14, 2.2f}}, {Tri, kOrange, {7.5f, 9.5f, 1, 14, 7.5f, 18.5f}}};
    // For the buttons of the text comparison: to the difference before, the next one, and saving.
    if (n == L"up") return {{Line, kBlue, {10, 18, 10, 7, 2.4f}}, {Tri, kBlue, {3.5f, 8.5f, 10, 1.5f, 16.5f, 8.5f}}};
    if (n == L"down") return {{Line, kBlue, {10, 2, 10, 13, 2.4f}}, {Tri, kBlue, {3.5f, 11.5f, 10, 18.5f, 16.5f, 11.5f}}};
    if (n == L"save")  // a disk
        return {{Box, kBlue, {2, 2, 18, 18, 2}}, {Box, kWhite, {5, 2.8f, 15, 8.5f, 0.6f}}, {Box, kBlue, {11.5f, 3.6f, 13.5f, 7.6f, 0}},
                {Box, kSky, {5, 11.5f, 15, 17, 0.8f}}};
    if (n == L"save-right")  // a smaller disk, and the side of the file it writes, both in the middle
        return {{Box, kBlue, {4, 0.5f, 16, 12.5f, 1.5f}}, {Box, kWhite, {6.25f, 1.1f, 13.75f, 5.4f, 0.5f}}, {Box, kBlue, {11.1f, 1.7f, 12.6f, 4.7f, 0}},
                {Box, kSky, {6.25f, 7.6f, 13.75f, 11.75f, 0.6f}}, {Line, kGreen, {3, 16.5f, 13, 16.5f, 2.6f}}, {Tri, kGreen, {12, 13, 17.5f, 16.5f, 12, 20}}};
    // And for its switches: only the differences, spaces left out, and capitals or not.
    if (n == L"onlydiff")  // a funnel
        return {{Box, kBlue, {2, 2, 18, 4.6f, 1}}, {Tri, kBlue, {2.5f, 4, 17.5f, 4, 10, 12}}, {Box, kBlue, {8.6f, 10, 11.4f, 18.5f, 0.8f}}};
    if (n == L"space")  // the sign for a space
        return {{Line, kBlue, {3, 9, 3, 15, 2.4f}}, {Line, kBlue, {3, 15, 17, 15, 2.4f}}, {Line, kBlue, {17, 15, 17, 9, 2.4f}}};
    if (n == L"blanks")  // the marks of two spaces and a tab
        return {{Disc, kBlue, {3, 10, 1.9f}}, {Disc, kBlue, {7.5f, 10, 1.9f}}, {Line, kBlue, {10.5f, 10, 16, 10, 2}}, {Tri, kBlue, {14.5f, 6, 19, 10, 14.5f, 14}}};
    if (n == L"case")  // A and a
        return LetterA(1.5f, 3, 9, 14, kBlue, 2.2f) + Shapes{{Ring, kOrange, {14.5f, 13.8f, 2.9f, 1.8f}}, {Line, kOrange, {17.4f, 10.5f, 17.4f, 17.5f, 1.8f}}};
    // And for the folder comparison: subfolders too, and equal files too.
    if (n == L"subtree")  // a folder with two below it
        return {{Box, kBlue, {1, 1.5f, 9, 7, 1}}, {Line, kBlue, {4, 7, 4, 16.5f, 1.5f}}, {Line, kBlue, {4, 10.5f, 9, 10.5f, 1.5f}}, {Line, kBlue, {4, 16.5f, 9, 16.5f, 1.5f}},
                {Box, kBlue, {10, 8, 18, 13, 1}}, {Box, kBlue, {10, 14, 18, 19, 1}}};
    if (n == L"same") return {{Line, kBlue, {3, 7, 17, 7, 2.6f}}, {Line, kBlue, {3, 13, 17, 13, 2.6f}}};
    if (n == L"swaprows")
        return {{Line, kBlue, {6, 18, 6, 7, 2.2f}}, {Tri, kBlue, {1.5f, 7.5f, 6, 1, 10.5f, 7.5f}}, {Line, kOrange, {14, 2, 14, 13, 2.2f}}, {Tri, kOrange, {9.5f, 12.5f, 14, 19, 18.5f, 12.5f}}};
    if (n == L"quad")
        return {{Box, kBlue, {1, 2, 19, 18, 2}}, {Box, kWhite, {2.5f, 3.5f, 9.3f, 9.3f, 0.6f}}, {Box, kYellow, {10.7f, 3.5f, 17.5f, 9.3f, 0.6f}},
                {Box, kWhite, {2.5f, 10.7f, 9.3f, 16.5f, 0.6f}}, {Box, kWhite, {10.7f, 10.7f, 17.5f, 16.5f, 0.6f}}};
    if (n == L"hidden") return {{Lens, kGray, {10, 10, 9.5f, 6.5f}}, {Lens, kWhite, {10, 10, 7.6f, 5}}, {Disc, kBlue, {10, 10, 3.6f}}, {Disc, kInk, {10, 10, 1.7f}}};
    if (n == L"git")
        return {{Line, kGit, {5.5f, 4, 5.5f, 16, 1.8f}}, {Line, kGit, {14.5f, 7, 14.5f, 9, 1.8f}}, {Line, kGit, {14.5f, 9, 5.5f, 13, 1.8f}},
                {Disc, kGit, {5.5f, 4, 2.8f}}, {Disc, kGit, {5.5f, 16, 2.8f}}, {Disc, kGit, {14.5f, 5.5f, 2.8f}}};
    if (n == L"server")
        return {{Box, kBlue, {2, 2, 18, 8, 1.5f}}, {Disc, kWhite, {5.5f, 5, 1.2f}}, {Line, kWhite, {10, 5, 15, 5, 1.2f}}, {Box, kBlue, {2, 9, 18, 15, 1.5f}},
                {Disc, kGreen, {5.5f, 12, 1.2f}}, {Line, kWhite, {10, 12, 15, 12, 1.2f}}, {Line, kGray, {10, 15, 10, 18, 1.6f}}, {Line, kGray, {4, 18, 16, 18, 1.6f}}};
    return {};
}

// How far the point is outside of a convex polygon or a star; negative inside.
float Polygon(const float* p, int n, float x, float y) {
    float best = 1e9f;
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float ax = p[2 * i], ay = p[2 * i + 1], ex = p[2 * j] - ax, ey = p[2 * j + 1] - ay, wx = x - ax, wy = y - ay;
        float t = std::clamp((wx * ex + wy * ey) / (ex * ex + ey * ey), 0.f, 1.f);
        best = std::min(best, std::hypot(wx - ex * t, wy - ey * t));
        if ((ay > y) != (ay + ey > y) && x < ex * (y - ay) / ey + ax) in = !in;
    }
    return in ? -best : best;
}

float Distance(const Shape& s, float x, float y) {
    const float* v = s.v;
    switch (s.kind) {
        case Box:
        case Frame: {
            float w = (v[2] - v[0]) / 2, h = (v[3] - v[1]) / 2;
            float dx = std::abs(x - v[0] - w) - w + v[4], dy = std::abs(y - v[1] - h) - h + v[4];
            float d = std::hypot(std::max(dx, 0.f), std::max(dy, 0.f)) + std::min(std::max(dx, dy), 0.f) - v[4];
            return s.kind == Box ? d : std::max(d, -v[5] - d);
        }
        case Disc: return std::hypot(x - v[0], y - v[1]) - v[2];
        case Ring: return std::abs(std::hypot(x - v[0], y - v[1]) - v[2]) - v[3] / 2;
        case Half: return std::max(std::abs(std::hypot(x - v[0], y - v[1]) - v[2]) - v[3] / 2, v[0] - x);
        case Wedge: return std::max({std::hypot(x - v[0], y - v[1]) - v[2], v[0] - x, y - v[1]});
        case Line: {
            float ex = v[2] - v[0], ey = v[3] - v[1], len = ex * ex + ey * ey;
            float t = len > 0 ? std::clamp(((x - v[0]) * ex + (y - v[1]) * ey) / len, 0.f, 1.f) : 0;
            return std::hypot(x - v[0] - ex * t, y - v[1] - ey * t) - v[4] / 2;
        }
        case Tri: return Polygon(v, 3, x, y);
        case Lens: {  // what two large circles share
            float r = (v[2] * v[2] + v[3] * v[3]) / (2 * v[3]), off = r - v[3];
            return std::max(std::hypot(x - v[0], y - v[1] - off), std::hypot(x - v[0], y - v[1] + off)) - r;
        }
        case Star: {
            float p[20];
            for (int i = 0; i < 10; ++i) {
                float a = 3.14159265f * i / 5, r = i % 2 ? v[2] * 0.45f : v[2];
                p[2 * i] = v[0] + r * std::sin(a);
                p[2 * i + 1] = v[1] - r * std::cos(a);
            }
            return Polygon(p, 10, x, y);
        }
    }
    return 1;
}

}  // namespace

std::vector<uint32_t> DrawIcon(const std::wstring& name, int px) {
    for (auto* side : {L"copy", L"move", L"save-right"})  // drawn to the right
        if (name == (std::wstring(side) == L"save-right" ? std::wstring(L"save-left") : std::wstring(side) + L"-left")) {
            auto v = DrawIcon(side, px);
            for (size_t row = 0; row < v.size(); row += (size_t)px) std::reverse(v.begin() + (ptrdiff_t)row, v.begin() + (ptrdiff_t)row + px);
            return v;
        }
    Shapes shapes = ShapesOf(name);
    if (shapes.empty() || px <= 0 || px > 1024) return {};
    std::vector<uint32_t> out((size_t)px * px);
    float unit = 20.f / px;
    for (int j = 0; j < px; ++j)
        for (int i = 0; i < px; ++i) {
            float c[4]{};  // alpha, red, green, blue
            for (auto& s : shapes) {
                float a = std::clamp(0.5f - Distance(s, (i + 0.5f) * unit, (j + 0.5f) * unit) / unit, 0.f, 1.f);
                if (a <= 0) continue;
                const float over[4]{1, (s.color >> 16 & 255) / 255.f, (s.color >> 8 & 255) / 255.f, (s.color & 255) / 255.f};
                for (int k = 0; k < 4; ++k) c[k] = c[k] * (1 - a) + over[k] * a;
            }
            uint32_t v = 0;
            for (float k : c) v = v << 8 | (uint32_t)(k * 255 + 0.5f);
            out[(size_t)j * px + i] = v;
        }
    return out;
}

}  // namespace core
