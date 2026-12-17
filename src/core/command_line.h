#pragma once
#include <string>

namespace core {

struct CommandLine {
    std::wstring program, args;  // the full path of the program or document, and the rest as it was typed
};

// What was typed into the path bar, taken as a command: "notepad", "cmd /k dir", "C:\My Tools\a.exe" -x.
// folder: where relative names start; empty if the panel does not show a folder of this computer.
// Programs are looked for in the PATH and in the list that Windows keeps for "Run", and only then in the folder: one
// that came with a download must not take the place of notepad. false: there is no such program.
bool FindCommand(const std::wstring& typed, const std::wstring& folder, CommandLine& out);

}  // namespace core
