#pragma once
#include <string>
#include <vector>

#include "core/file_ops.h"

namespace core {

// File operations with a server, the counterpart of file_ops.h. Blocking, from a worker thread. A file appears under
// its name only once it is complete, and one that is replaced stays as it is until then. What happens on the server
// cannot be undone; only downloads can.

// src: places on one server. dest: a folder of this computer.
OpResult Download(const std::vector<std::wstring>& src, const std::wstring& dest, Hooks& h, Progress& p);
// src: files and folders of this computer. dest: a folder on a server, which must exist.
OpResult Upload(const std::vector<std::wstring>& src, const std::wstring& dest, Hooks& h, Progress& p);
// For good: a server has no Recycle Bin. A link is removed, never what it leads to.
OpResult RemoteDelete(const std::vector<std::wstring>& src, Hooks& h, Progress& p);
OpResult RemoteRename(const std::wstring& path, const std::wstring& newName, Hooks& h, Progress& p);
OpResult RemoteMakeFolder(const std::wstring& dir, const std::wstring& name, Hooks& h, Progress& p);
// One file into dir, a new folder for temporary copies. The program that opens it is told that it is from the Internet.
OpResult DownloadTemp(const std::wstring& src, const std::wstring& dir, std::wstring& file, Hooks& h, Progress& p);

// Empty when the server can take the name, otherwise the reason. It may well be one that Windows would not take.
std::wstring CheckRemoteName(const std::wstring& name);
// What the name becomes on this computer: "a:b" -> "a_b", "con.txt" -> "_con.txt". Never leads to another folder.
std::wstring LocalName(const std::wstring& name);

}  // namespace core
