#pragma once
#include <string>

#include "core/remote.h"

namespace core {

// One line of what an FTP server tells of a folder. The name stays in the encoding of the server.
struct FtpLine {
    std::string name;
    bool dir = false, link = false, sized = false;
    unsigned long long size = 0;
    FILETIME mtime{};
    int mode = -1;
};
bool ParseMlsd(const std::string& line, FtpLine& out);  // false: not an entry, as that of the folder itself
// The answers to LIST, which were made to be read by people: as "ls -l" writes them, or DOS.
bool ParseList(const std::string& line, const SYSTEMTIME& now, FtpLine& out);
int PasvPort(const std::string& reply);  // 0: none. The address in it is not used: it may lead elsewhere
int EpsvPort(const std::string& reply);

}  // namespace core
