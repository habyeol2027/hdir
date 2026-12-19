#pragma once
#include <string>
#include <vector>

#include "core/settings.h"

namespace core {

// What the toolbar holds, in order. Commands go by name, so that a settings file outlives changes to the program.
struct ToolItem {
    enum Kind { Command, Separator, Folder, Program };
    Kind kind = Separator;
    std::wstring target;    // the name of the command, or a path
    std::wstring label;     // given by the user; empty: after the target
    std::wstring args;      // Program: may hold {files} and {folder}
    bool pass = false;      // Program: gets the selected files
    bool showName = false;  // next to the icon
    bool operator==(const ToolItem&) const = default;
};
using ToolItems = std::vector<ToolItem>;
constexpr size_t kMaxTools = 100;

ToolItems DefaultTools();
ToolItems LoadTools(const Settings& s);  // the default ones if none were ever saved
void SaveTools(Settings& s, const ToolItems& items);

// The programs that the user has added to the quick menu. They are started without the selected files.
constexpr size_t kMaxQuick = 30;
ToolItems LoadQuick(const Settings& s);
void SaveQuick(Settings& s, const ToolItems& items);

// A button for something dropped on the toolbar. Documents are opened, programs also get the selected files.
ToolItem ToolFor(const std::wstring& path, bool folder);

// slot: the gap it goes into, 0 being the one before the first item. false: it stays where it is.
bool MoveTool(ToolItems& items, size_t from, size_t slot);
void RemoveTool(ToolItems& items, size_t at);  // and a separator that is left with nothing to separate
bool RemoveCommand(ToolItems& items, const std::wstring& name);  // false: it was not there

// The command line after the program. The files go where {files} is, or else at the end.
std::wstring ToolArguments(const ToolItem& t, const std::wstring& folder, const std::vector<std::wstring>& files);

}  // namespace core
