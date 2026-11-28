#pragma once

#include "cyprisme/math/Vectors.h"
#include <cmath>
#include <cstdint>

namespace cyprisme {

/// Double-precision absolute world position (sub-millimeter precision up to ~4.5 billion km).
struct WorldPos {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    [[nodiscard]] constexpr Vec3d asVec3d() const noexcept {
        return {x, y, z};
    }

    [[nodiscard]] static constexpr WorldPos fromVec3d(const Vec3d& v) noexcept {
        return {v.x, v.y, v.z};
    }

    [[nodiscard]] constexpr WorldPos operator+(const Vec3d& delta) const noexcept {
        return {x + delta.x, y + delta.y, z + delta.z};
    }

    [[nodiscard]] constexpr WorldPos operator-(const Vec3d& delta) const noexcept {
        return {x - delta.x, y - delta.y, z - delta.z};
    }

    [[nodiscard]] constexpr Vec3d operator-(const WorldPos& rhs) const noexcept {
        return {x - rhs.x, y - rhs.y, z - rhs.z};
    }

    [[nodiscard]] constexpr bool operator==(const WorldPos&) const noexcept = default;
};

/// Default sector size in meters (1,000 km = 1,000,000 m).
inline constexpr double kDefaultSectorSizeMeters = 1'000'000.0;

/// Galactic-scale hierarchical coordinate: 64-bit integer sector index + double-precision local offset.
struct SectorCoord {
    std::int64_t sx = 0;
    std::int64_t sy = 0;
    std::int64_t sz = 0;
    Vec3d local{0.0, 0.0, 0.0};

    [[nodiscard]] constexpr bool operator==(const SectorCoord&) const noexcept = default;
};

/// Converts an object world position to camera-relative float3 without intermediate float precision loss.
[[nodiscard]] constexpr Vec3 toCameraRelative(const WorldPos& objectPos,
                                              const WorldPos& cameraPos) noexcept {
    return {
        static_cast<float>(objectPos.x - cameraPos.x),
        static_cast<float>(objectPos.y - cameraPos.y),
        static_cast<float>(objectPos.z - cameraPos.z),
    };
}

/// Normalizes a SectorCoord so that local coordinates stay within [0, sectorSize).
[[nodiscard]] inline SectorCoord normalizeSectorCoord(
    const SectorCoord& coord, double sectorSize = kDefaultSectorSizeMeters) noexcept {
    if (sectorSize <= 0.0 || !std::isfinite(sectorSize)) {
        return coord;
    }
    const auto shiftAxis = [sectorSize](std::int64_t& sector, double& offset) noexcept {
        const double steps = std::floor(offset / sectorSize);
        if (steps != 0.0) {
            sector += static_cast<std::int64_t>(steps);
            offset -= steps * sectorSize;
        }
    };
    SectorCoord out = coord;
    shiftAxis(out.sx, out.local.x);
    shiftAxis(out.sy, out.local.y);
    shiftAxis(out.sz, out.local.z);
    return out;
}

/// Computes exact double-precision displacement (object - reference) across sectors.
[[nodiscard]] constexpr Vec3d sectorDelta(
    const SectorCoord& objectPos, const SectorCoord& referencePos,
    double sectorSize = kDefaultSectorSizeMeters) noexcept {
    const double dx = static_cast<double>(objectPos.sx - referencePos.sx) * sectorSize +
                      (objectPos.local.x - referencePos.local.x);
    const double dy = static_cast<double>(objectPos.sy - referencePos.sy) * sectorSize +
                      (objectPos.local.y - referencePos.local.y);
    const double dz = static_cast<double>(objectPos.sz - referencePos.sz) * sectorSize +
                      (objectPos.local.z - referencePos.local.z);
    return {dx, dy, dz};
}

/// Converts a galactic SectorCoord to camera-relative float3 with zero intermediate float precision loss.
[[nodiscard]] constexpr Vec3 toCameraRelative(
    const SectorCoord& objectPos, const SectorCoord& cameraPos,
    double sectorSize = kDefaultSectorSizeMeters) noexcept {
    const Vec3d d = sectorDelta(objectPos, cameraPos, sectorSize);
    return {
        static_cast<float>(d.x),
        static_cast<float>(d.y),
        static_cast<float>(d.z),
    };
}

[[nodiscard]] inline SectorCoord worldPosToSector(
    const WorldPos& pos, double sectorSize = kDefaultSectorSizeMeters) noexcept {
    SectorCoord sc{};
    sc.local = pos.asVec3d();
    return normalizeSectorCoord(sc, sectorSize);
}

[[nodiscard]] constexpr WorldPos sectorToWorldPos(
    const SectorCoord& coord, double sectorSize = kDefaultSectorSizeMeters) noexcept {
    return {
        static_cast<double>(coord.sx) * sectorSize + coord.local.x,
        static_cast<double>(coord.sy) * sectorSize + coord.local.y,
        static_cast<double>(coord.sz) * sectorSize + coord.local.z,
    };
}

} // namespace cyprisme
