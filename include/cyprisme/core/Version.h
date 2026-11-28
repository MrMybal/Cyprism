#pragma once

#include <cstdint>

#define CYPRISME_VERSION_MAJOR 0
#define CYPRISME_VERSION_MINOR 3
#define CYPRISME_VERSION_PATCH 0

#define CYPRISME_FORMAT_VERSION_MAJOR 1
#define CYPRISME_FORMAT_VERSION_MINOR 1

namespace cyprisme {

struct VersionInfo {
    std::uint32_t major = CYPRISME_VERSION_MAJOR;
    std::uint32_t minor = CYPRISME_VERSION_MINOR;
    std::uint32_t patch = CYPRISME_VERSION_PATCH;
    std::uint16_t formatMajor = CYPRISME_FORMAT_VERSION_MAJOR;
    std::uint16_t formatMinor = CYPRISME_FORMAT_VERSION_MINOR;
};

[[nodiscard]] constexpr VersionInfo libraryVersion() noexcept {
    return VersionInfo{};
}

[[nodiscard]] constexpr const char* versionString() noexcept {
    return "0.3.0";
}

} // namespace cyprisme
