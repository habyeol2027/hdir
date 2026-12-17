#pragma once
#include <string>

namespace core {

// What to start a terminal with, in a folder that is its current one. The path itself is never among the arguments:
// Windows Terminal would take a ; in it for a new command.

// settings: the content of the settings.json of Windows Terminal, empty when there is none.
std::wstring TerminalArguments(const std::wstring& folder, const std::string& settings);
std::wstring PowerShellArguments(const std::wstring& folder);

}  // namespace core
