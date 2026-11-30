#pragma once

// CySkalyr inside Cyprisme (migration phase 2).
//
// Every computation of the library goes through CySkalyr's types and functions. The public
// headers still use Cyprisme's own types until phase 3; this header converts between the two at
// the edge of each function. The conversions copy components and never round: the layouts agree
// (same component order, matrices stored by columns with the translation in floats 12 to 14).
// Only the empty box differs: Cyprisme stores it as +-FLT_MAX, CySkalyr as +-infinity.
//
// This header and its conversions disappear in phase 3, when the public types become CySkalyr's.

#include "cyprisme/math/Bounds.h"
#include "cyprisme/math/Lwc.h"
#include "cyprisme/math/Vectors.h"

#include <cyskalyr/conventions/CoordinateSystems.h>
#include <cyskalyr/core/Math.h>
#include <cyskalyr/core/Scalar.h>
#include <cyskalyr/extra/Half.h>
#include <cyskalyr/extra/Packing.h>
#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Mat3.h>
#include <cyskalyr/linear/Mat4.h>
#include <cyskalyr/linear/Quat.h>
#include <cyskalyr/linear/Vec2.h>
#include <cyskalyr/linear/Vec3.h>
#include <cyskalyr/linear/Vec4.h>

namespace cyprisme::detail {

namespace sk = cyskalyr;

/// The up direction of Cyngine's frame (+Z): the fallback of normals that have none.
inline constexpr sk::Vec3 kUp{0.0f, 0.0f, 1.0f};

/// Below this length a vector has no direction for Cyprisme: the threshold of the former
/// normalizeSafe (squared length 1e-20), so that the same inputs fall back.
inline constexpr float kMinDirectionLength = 1.0e-10f;

[[nodiscard]] constexpr sk::Vec2 toSk(const Vec2& v) noexcept { return {v.x, v.y}; }
[[nodiscard]] constexpr sk::Vec3 toSk(const Vec3& v) noexcept { return {v.x, v.y, v.z}; }
[[nodiscard]] constexpr sk::DVec3 toSk(const Vec3d& v) noexcept { return {v.x, v.y, v.z}; }
[[nodiscard]] constexpr sk::DVec3 toSk(const WorldPos& v) noexcept { return {v.x, v.y, v.z}; }
[[nodiscard]] constexpr sk::Vec4 toSk(const Vec4& v) noexcept { return {v.x, v.y, v.z, v.w}; }
[[nodiscard]] constexpr sk::Quat toSk(const Quat& q) noexcept { return {q.x, q.y, q.z, q.w}; }

[[nodiscard]] constexpr Vec2 fromSk(const sk::Vec2& v) noexcept { return {v.x, v.y}; }
[[nodiscard]] constexpr Vec3 fromSk(const sk::Vec3& v) noexcept { return {v.x, v.y, v.z}; }
[[nodiscard]] constexpr Vec3d fromSk(const sk::DVec3& v) noexcept { return {v.x, v.y, v.z}; }
[[nodiscard]] constexpr Vec4 fromSk(const sk::Vec4& v) noexcept { return {v.x, v.y, v.z, v.w}; }
[[nodiscard]] constexpr Quat fromSk(const sk::Quat& q) noexcept { return {q.x, q.y, q.z, q.w}; }

[[nodiscard]] constexpr sk::Mat4 toSk(const Mat4& m) noexcept {
    const float* e = m.m;
    return {{e[0], e[1], e[2], e[3]}, {e[4], e[5], e[6], e[7]}, {e[8], e[9], e[10], e[11]},
            {e[12], e[13], e[14], e[15]}};
}
[[nodiscard]] constexpr sk::DMat4 toSk(const Mat4d& m) noexcept {
    const double* e = m.m;
    return {{e[0], e[1], e[2], e[3]}, {e[4], e[5], e[6], e[7]}, {e[8], e[9], e[10], e[11]},
            {e[12], e[13], e[14], e[15]}};
}
[[nodiscard]] constexpr Mat4 fromSk(const sk::Mat4& m) noexcept {
    return {{m.c0.x, m.c0.y, m.c0.z, m.c0.w, m.c1.x, m.c1.y, m.c1.z, m.c1.w, m.c2.x, m.c2.y, m.c2.z,
             m.c2.w, m.c3.x, m.c3.y, m.c3.z, m.c3.w}};
}
[[nodiscard]] constexpr Mat4d fromSk(const sk::DMat4& m) noexcept {
    return {{m.c0.x, m.c0.y, m.c0.z, m.c0.w, m.c1.x, m.c1.y, m.c1.z, m.c1.w, m.c2.x, m.c2.y, m.c2.z,
             m.c2.w, m.c3.x, m.c3.y, m.c3.z, m.c3.w}};
}

[[nodiscard]] constexpr sk::Aabb toSk(const Aabb3f& box) noexcept {
    return box.isEmpty() ? sk::Aabb{} : sk::Aabb{toSk(box.min), toSk(box.max)};
}
[[nodiscard]] constexpr Aabb3f fromSk(const sk::Aabb& box) noexcept {
    return box.isEmpty() ? Aabb3f::empty() : Aabb3f{fromSk(box.lower), fromSk(box.upper)};
}

[[nodiscard]] constexpr sk::Sphere toSk(const BoundingSphere& s) noexcept { return {toSk(s.center), s.radius}; }
[[nodiscard]] constexpr BoundingSphere fromSk(const sk::Sphere& s) noexcept { return {fromSk(s.center), s.radius}; }

/// The planes as they are: Cyprisme's convention is CySkalyr's (inward normals,
/// dot(n, p) + d >= 0 inside). The normals are not required to be unit vectors here.
[[nodiscard]] constexpr sk::Frustum toSk(const FrustumPlanes& f) noexcept {
    sk::Frustum out;
    for (int i = 0; i < 6; ++i) {
        out.planes[i].normal = {f.planes[i].x, f.planes[i].y, f.planes[i].z};
        out.planes[i].d = f.planes[i].w;
    }
    return out;
}

/// The box of a non-empty Cyprisme box as a sphere (CySkalyr's Sphere::fromAabb); the empty box
/// gives the zero sphere, as BoundingSphere::fromAabb does.
[[nodiscard]] constexpr BoundingSphere sphereOfBox(const Aabb3f& box) noexcept {
    return box.isEmpty() ? BoundingSphere{} : fromSk(sk::Sphere::fromAabb(toSk(box)));
}

/// normalizeOr with Cyprisme's threshold.
[[nodiscard]] constexpr Vec3 normalizeOr(const Vec3& v, const sk::Vec3& fallback) noexcept {
    return fromSk(sk::normalizeOr(toSk(v), fallback, kMinDirectionLength));
}

} // namespace cyprisme::detail
