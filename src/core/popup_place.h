#pragma once
#include <algorithm>

namespace core {

// Where a list opens beside a button, all on one axis of the screen: below it, or above with up. With too little room
// there it goes to the other side, and if that is too small as well, to the larger one, to be scrolled.
struct PopupPlace { int top, height; };
inline PopupPlace PlacePopup(int want, int buttonTop, int buttonBottom, int screenTop, int screenBottom, bool up) {
    int above = std::max(0, buttonTop - screenTop), below = std::max(0, screenBottom - buttonBottom);
    if (want > (up ? above : below)) up = want <= above || (want > below && above > below);
    int height = std::min(want, up ? above : below);
    return {up ? buttonTop - height : buttonBottom, height};
}

}  // namespace core
