#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

namespace core {

// What dragging an item of a list does.
// slot: the gap it goes into, 0 being the one before the first item. false: it stays where it is.
template <class T>
bool MoveItem(std::vector<T>& items, size_t from, size_t slot) {
    if (from >= items.size() || slot > items.size() || slot == from || slot == from + 1) return false;
    auto b = items.begin();
    if (slot < from) std::rotate(b + slot, b + from, b + from + 1);
    else std::rotate(b + from, b + from + 1, b + slot);
    return true;
}

}  // namespace core
