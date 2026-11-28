#pragma once

#include "cyprisme/math/Vectors.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace cyprisme {

struct Aabb3f {
    Vec3 min{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
             std::numeric_limits<float>::max()};
    Vec3 max{-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
             -std::numeric_limits<float>::max()};

    [[nodiscard]] static constexpr Aabb3f empty() noexcept {
        return Aabb3f{};
    }

    [[nodiscard]] constexpr bool isEmpty() const noexcept {
        return min.x > max.x || min.y > max.y || min.z > max.z;
    }

    constexpr void expand(const Vec3& p) noexcept {
        if (p.x < min.x) min.x = p.x;
        if (p.y < min.y) min.y = p.y;
        if (p.z < min.z) min.z = p.z;
        if (p.x > max.x) max.x = p.x;
        if (p.y > max.y) max.y = p.y;
        if (p.z > max.z) max.z = p.z;
    }

    constexpr void expandBox(const Aabb3f& other) noexcept {
        if (other.isEmpty()) {
            return;
        }
        expand(other.min);
        expand(other.max);
    }

    [[nodiscard]] constexpr Vec3 center() const noexcept {
        return {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f, (min.z + max.z) * 0.5f};
    }

    [[nodiscard]] constexpr Vec3 extent() const noexcept {
        if (isEmpty()) {
            return {0.0f, 0.0f, 0.0f};
        }
        return {max.x - min.x, max.y - min.y, max.z - min.z};
    }

    [[nodiscard]] constexpr bool contains(const Vec3& p, float eps = 0.0f) const noexcept {
        return p.x >= min.x - eps && p.x <= max.x + eps && p.y >= min.y - eps &&
               p.y <= max.y + eps && p.z >= min.z - eps && p.z <= max.z + eps;
    }
};

struct Aabb3d {
    Vec3d min{std::numeric_limits<double>::max(), std::numeric_limits<double>::max(),
              std::numeric_limits<double>::max()};
    Vec3d max{-std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
              -std::numeric_limits<double>::max()};

    [[nodiscard]] static constexpr Aabb3d empty() noexcept {
        return Aabb3d{};
    }

    [[nodiscard]] constexpr bool isEmpty() const noexcept {
        return min.x > max.x || min.y > max.y || min.z > max.z;
    }

    constexpr void expand(const Vec3d& p) noexcept {
        if (p.x < min.x) min.x = p.x;
        if (p.y < min.y) min.y = p.y;
        if (p.z < min.z) min.z = p.z;
        if (p.x > max.x) max.x = p.x;
        if (p.y > max.y) max.y = p.y;
        if (p.z > max.z) max.z = p.z;
    }

    constexpr void expandBox(const Aabb3d& other) noexcept {
        if (other.isEmpty()) {
            return;
        }
        expand(other.min);
        expand(other.max);
    }

    [[nodiscard]] constexpr Vec3d center() const noexcept {
        return {(min.x + max.x) * 0.5, (min.y + max.y) * 0.5, (min.z + max.z) * 0.5};
    }

    [[nodiscard]] constexpr Vec3d extent() const noexcept {
        if (isEmpty()) {
            return {0.0, 0.0, 0.0};
        }
        return {max.x - min.x, max.y - min.y, max.z - min.z};
    }

    [[nodiscard]] static constexpr Aabb3d fromAabb3f(const Aabb3f& box) noexcept {
        if (box.isEmpty()) {
            return empty();
        }
        return {{static_cast<double>(box.min.x), static_cast<double>(box.min.y),
                 static_cast<double>(box.min.z)},
                {static_cast<double>(box.max.x), static_cast<double>(box.max.y),
                 static_cast<double>(box.max.z)}};
    }
};

struct BoundingSphere {
    Vec3 center{0.0f, 0.0f, 0.0f};
    float radius = 0.0f;

    [[nodiscard]] static inline BoundingSphere fromAabb(const Aabb3f& box) noexcept {
        if (box.isEmpty()) {
            return {};
        }
        const Vec3 c = box.center();
        const Vec3 half = box.extent() * 0.5f;
        return {c, length(half)};
    }

    [[nodiscard]] inline bool encloses(const BoundingSphere& child, float eps = 1e-4f) const noexcept {
        const float dist = length(child.center - center);
        return dist + child.radius <= radius + eps;
    }

    [[nodiscard]] static inline BoundingSphere merge(const BoundingSphere& a,
                                                     const BoundingSphere& b) noexcept {
        if (a.radius <= 0.0f) {
            return b;
        }
        if (b.radius <= 0.0f) {
            return a;
        }
        const Vec3 delta = b.center - a.center;
        const float dist = length(delta);
        if (dist + b.radius <= a.radius) {
            return a;
        }
        if (dist + a.radius <= b.radius) {
            return b;
        }
        const float newRadius = (dist + a.radius + b.radius) * 0.5f;
        const float t = (dist > 1e-12f) ? ((newRadius - a.radius) / dist) : 0.0f;
        return {a.center + delta * t, newRadius};
    }
};

struct NormalCone {
    Vec3 apex{0.0f, 0.0f, 0.0f};
    Vec3 axis{0.0f, 0.0f, 1.0f};
    /// Backface culling cutoff: dot(center - camPos, axis) >= cutoff * dist + radius => culled.
    /// Value >= 1.0f means degenerate / never culled.
    float cutoff = 1.0f;
};

struct FrustumPlanes {
    /// Six inward-facing planes stored as (nx, ny, nz, d) where dot(n, p) + d >= 0 is inside.
    Vec4 planes[6]{};

    [[nodiscard]] inline bool intersectsSphere(const BoundingSphere& s) const noexcept {
        for (int i = 0; i < 6; ++i) {
            const float dist = planes[i].x * s.center.x + planes[i].y * s.center.y +
                               planes[i].z * s.center.z + planes[i].w;
            if (dist < -s.radius) {
                return false;
            }
        }
        return true;
    }
};

} // namespace cyprisme
