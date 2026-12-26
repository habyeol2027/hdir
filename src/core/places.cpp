#include "core/places.h"

#include <cwchar>

#include "core/i18n.h"
#include "core/path_util.h"

namespace core {

ListResult ListPlaces(const std::vector<NamedPlace>& places, Labels& labels) {
    ListResult r;
    for (auto& p : places) {
        Entry e;
        char key[16];
        snprintf(key, sizeof key, "%08u", (unsigned)r.entries.size());
        e.key = key;
        e.name = p.path;
        e.attr = FILE_ATTRIBUTE_DIRECTORY;
        e.place = Entry::Own;
        labels[p.path] = p.label;
        r.entries.push_back(std::move(e));
    }
    return r;
}

std::wstring DriveName(const std::wstring& root) {
    switch (GetDriveTypeW(root.c_str())) {
        case DRIVE_FIXED: {
            wchar_t vol[64] = L"";
            GetVolumeInformationW(root.c_str(), vol, 64, nullptr, nullptr, nullptr, nullptr, 0);
            return *vol ? vol : Tr(L"Local disk");
        }
        case DRIVE_REMOTE: return Tr(L"Network");
        case DRIVE_REMOVABLE: return Tr(L"Removable");
        case DRIVE_CDROM: return L"CD/DVD";
    }
    return L"";
}

std::vector<NamedPlace> Drives() {
    std::vector<NamedPlace> v;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask >> i & 1)) continue;
        std::wstring root = std::wstring(1, (wchar_t)(L'A' + i)) + L":\\", label = root.substr(0, 2);
        if (std::wstring name = DriveName(root); !name.empty()) label += L"  " + name;
        ULARGE_INTEGER avail{}, all{};
        if (GetDriveTypeW(root.c_str()) == DRIVE_FIXED && GetDiskFreeSpaceExW(root.c_str(), &avail, &all, nullptr))
            label += L"   ·   " + Tr(L"{0} free of {1}", FormatSize(avail.QuadPart), FormatSize(all.QuadPart));
        v.push_back({label, root});
    }
    return v;
}

}  // namespace core
