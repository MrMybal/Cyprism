#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace cyprisme {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i8 = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using f32 = float;
using f64 = double;
using usize = std::size_t;

inline constexpr u32 kInvalidId = std::numeric_limits<u32>::max();
inline constexpr u16 kInvalidSlot = std::numeric_limits<u16>::max();

template <typename Tag>
struct TypedHandle {
    u32 value = kInvalidId;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return value != kInvalidId;
    }

    [[nodiscard]] constexpr bool operator==(const TypedHandle&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const TypedHandle&) const noexcept = default;
};

struct MeshletTag {};
struct ClusterGroupTag {};
struct DagNodeTag {};
struct PageTag {};
struct MaterialSlotTag {};
struct BoneTag {};
struct MorphTargetTag {};

using MeshletId = TypedHandle<MeshletTag>;
using ClusterGroupId = TypedHandle<ClusterGroupTag>;
using DagNodeId = TypedHandle<DagNodeTag>;
using PageId = TypedHandle<PageTag>;
using MaterialSlotId = TypedHandle<MaterialSlotTag>;
using BoneId = TypedHandle<BoneTag>;
using MorphTargetId = TypedHandle<MorphTargetTag>;

enum class SurfaceFlags : u32 {
    None = 0u,
    Opaque = 1u << 0,
    AlphaMasked = 1u << 1,
    AlphaTested = AlphaMasked,
    Translucent = 1u << 2,
    DoubleSided = 1u << 3,
    NoShadow = 1u << 4,
    BlocksCollision = 1u << 5,
    BlocksVisibility = 1u << 6,
    RenderOnly = 1u << 7,
    DefaultOpaque = Opaque | BlocksCollision | BlocksVisibility,
};

[[nodiscard]] constexpr SurfaceFlags operator|(SurfaceFlags a, SurfaceFlags b) noexcept {
    return static_cast<SurfaceFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

[[nodiscard]] constexpr SurfaceFlags operator&(SurfaceFlags a, SurfaceFlags b) noexcept {
    return static_cast<SurfaceFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

[[nodiscard]] constexpr SurfaceFlags operator~(SurfaceFlags a) noexcept {
    return static_cast<SurfaceFlags>(~static_cast<u32>(a));
}

constexpr SurfaceFlags& operator|=(SurfaceFlags& a, SurfaceFlags b) noexcept {
    a = a | b;
    return a;
}

constexpr SurfaceFlags& operator&=(SurfaceFlags& a, SurfaceFlags b) noexcept {
    a = a & b;
    return a;
}

[[nodiscard]] constexpr bool hasFlag(SurfaceFlags value, SurfaceFlags flag) noexcept {
    return (static_cast<u32>(value) & static_cast<u32>(flag)) == static_cast<u32>(flag);
}

enum class MeshFlags : u32 {
    None = 0u,
    HasNormals = 1u << 0,
    HasTangents = 1u << 1,
    HasUv0 = 1u << 2,
    HasUv1 = 1u << 3,
    HasColors = 1u << 4,
    HasSkinning = 1u << 5,
    HasMorphTargets = 1u << 6,
    DynamicPositions = 1u << 7,
    HasClusterDag = 1u << 8,
    HasCollisionProxy = 1u << 9,
    HasVisibilityProxy = 1u << 10,
    HasRtMetadata = 1u << 11,
    HasOpacityMicromaps = 1u << 12,
};

[[nodiscard]] constexpr MeshFlags operator|(MeshFlags a, MeshFlags b) noexcept {
    return static_cast<MeshFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

[[nodiscard]] constexpr MeshFlags operator&(MeshFlags a, MeshFlags b) noexcept {
    return static_cast<MeshFlags>(static_cast<u32>(a) & static_cast<u32>(b));
}

constexpr MeshFlags& operator|=(MeshFlags& a, MeshFlags b) noexcept {
    a = a | b;
    return a;
}

[[nodiscard]] constexpr bool hasFlag(MeshFlags value, MeshFlags flag) noexcept {
    return (static_cast<u32>(value) & static_cast<u32>(flag)) == static_cast<u32>(flag);
}

[[nodiscard]] constexpr u32 makeFourCC(char a, char b, char c, char d) noexcept {
    return static_cast<u32>(static_cast<u8>(a)) |
           (static_cast<u32>(static_cast<u8>(b)) << 8u) |
           (static_cast<u32>(static_cast<u8>(c)) << 16u) |
           (static_cast<u32>(static_cast<u8>(d)) << 24u);
}

} // namespace cyprisme
