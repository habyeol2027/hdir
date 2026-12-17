#include "core/terminal.h"

namespace core {

// Windows PowerShell takes its first folder for a pattern, so in one like "a [1]" it starts elsewhere.
// It has to go there by itself then; the folder of its process is the right one.
std::wstring PowerShellArguments(const std::wstring& folder) {
    if (folder.find(L'[') == std::wstring::npos) return L"";
    return L"-NoExit -Command Set-Location -LiteralPath ([Environment]::CurrentDirectory)";
}

// Whether a new tab runs Windows PowerShell, as it does unless the user has chosen another profile.
static bool IsPowerShell(const std::string& settings) {
    size_t at = settings.find("\"defaultProfile\"");
    if (at == std::string::npos) return true;
    size_t from = settings.find('"', at + 16), to = from == std::string::npos ? from : settings.find('"', from + 1);
    if (to == std::string::npos) return true;
    std::string profile = settings.substr(from + 1, to - from - 1);
    return profile == "{61c54bbd-c2c6-5271-96e7-009a87ff44bf}" || profile == "Windows PowerShell";
}

std::wstring TerminalArguments(const std::wstring& folder, const std::string& settings) {
    std::wstring args = L"-d .", shell = PowerShellArguments(folder);
    if (!shell.empty() && IsPowerShell(settings)) args += L" powershell.exe " + shell;
    return args;
}

}  // namespace core
