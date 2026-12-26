#pragma once
#include <map>
#include <string>
#include <vector>

#include "core/dir_listing.h"

namespace core {

// What the list shows for kThisPc and kFavorites. The names of the entries are whole paths, which JoinPath leaves as
// they are; what the user sees instead is in the labels.
struct NamedPlace { std::wstring label, path; };
using Labels = std::map<std::wstring, std::wstring>;  // by the name of the entry

// Sorted by name they keep this order.
ListResult ListPlaces(const std::vector<NamedPlace>& places, Labels& labels);

// The drives of this computer. Only local disks are asked for their name and space: others can block while offline.
std::vector<NamedPlace> Drives();
std::wstring DriveName(const std::wstring& root);  // "Windows", "Local disk", "Removable"; "" if there is nothing to say

}  // namespace core
