#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "cyprisme/runtime/Reader.h"

#include <istream>

namespace cyprisme::detail {

/// Reads the header and the section directory of an open `.cyprisme` file, with the checks of
/// `inspectCyprismeHeader` against the real size of the file. Everything that opens a file to read a part
/// of it starts here: no count of the file is used before it is checked.
[[nodiscard]] Result<FileHeaderInfo> readFileHead(std::istream& file);

/// Reads `out.size()` bytes at `offset`.
[[nodiscard]] Status readFileRange(std::istream& file, u64 offset, MutableByteSpan out);

} // namespace cyprisme::detail
