#pragma once
#include <cstddef>
#include <functional>

namespace core {

// Deflate64, which Windows Explorer and others use for large files in a ZIP; zlib does not know it.
// source: the next piece of the packed data, false when there is none. sink: takes what has been
// unpacked, false to stop. Returns true when the data was sound and complete.
bool Inflate64(const std::function<bool(const unsigned char*& data, size_t& size)>& source,
               const std::function<bool(const unsigned char* data, size_t size)>& sink);

}  // namespace core
