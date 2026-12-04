#pragma once

namespace cyprisme::detail {

/// Below this length (cm) a vector has no direction: the threshold of the former normalizeSafe.
/// One definition for every source file, so a unity build can put them in one translation unit.
inline constexpr float kMinDirectionLength = 1.0e-10f;

} // namespace cyprisme::detail
