#pragma once

#include <filesystem>
#include <string_view>
#include <system_error>

namespace cyprisme::detail {

/// A file name of the library, which is UTF-8, as a path. Handed to a stream as a
/// std::string, Windows reads it in the code page of the machine: a folder with an accent or any
/// non-Latin name was not found. Every stream of the library opens its file through this.
/// A name that is not UTF-8 names no file: the empty path, which no stream opens (the conversion throws).
[[nodiscard]] inline std::filesystem::path utf8Path(std::string_view utf8) {
    try {
        return std::filesystem::path(
            std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
    } catch (const std::system_error&) {
        return {};
    }
}

} // namespace cyprisme::detail
