#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Mat4.h>
#include <cyskalyr/linear/Quat.h>
#include <cyskalyr/linear/Vec2.h>
#include <cyskalyr/linear/Vec3.h>
#include <cyskalyr/linear/Vec4.h>
#include "cyprisme/runtime/Asset.h"

#include <vector>

namespace cyprisme {

/// Per-material/surface-flag geometry slice inside a bottom-level acceleration structure (BLAS).
struct BlasGeometrySlice {
    u32 materialIndex = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    u32 firstIndex = 0;
    u32 indexCount = 0;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};

    [[nodiscard]] bool isOpaque() const noexcept {
        return hasFlag(surfaceFlags, SurfaceFlags::Opaque) &&
               !hasFlag(surfaceFlags, SurfaceFlags::AlphaMasked) &&
               !hasFlag(surfaceFlags, SurfaceFlags::Translucent);
    }
    [[nodiscard]] bool isAlphaMasked() const noexcept {
        return hasFlag(surfaceFlags, SurfaceFlags::AlphaMasked);
    }
    [[nodiscard]] bool isDoubleSided() const noexcept {
        return hasFlag(surfaceFlags, SurfaceFlags::DoubleSided);
    }
};

/// API-agnostic BLAS build descriptor (position-only stream + indexed slices by surface flags).
/// Ready to plug into Vulkan `VK_KHR_acceleration_structure`, DXR, or Metal without GPU headers.
struct BlasBuildDesc {
    u32 sourceLodLevel = 0;
    bool allowUpdate = false;
    bool preferFastTrace = true;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
    std::vector<cyskalyr::Vec3> positions;
    /// UV0 aligned with `positions` (only with `BlasBuildOptions::includeUv0`).
    std::vector<cyskalyr::Vec2> uv0;
    std::vector<u32> indices;
    std::vector<BlasGeometrySlice> geometries;
};

struct BlasBuildOptions {
    /// Also decode UV0 per BLAS vertex (needed to cook opacity micromaps in BLAS order).
    bool includeUv0 = false;
};

/// Spatially coherent cluster-group BLAS descriptor (portable NVIDIA/AMD/Intel/Mobile RT streaming).
struct ClusterGroupBlasDesc {
    u32 groupIndex = 0;
    u32 pageIndex = 0;
    u32 firstMeshlet = 0;
    u32 meshletCount = 0;
    u32 totalVertices = 0;
    u32 totalTriangles = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
    cyskalyr::Sphere boundingSphere{};
};

/// Individual cluster descriptor for Cluster Acceleration Structures (CLAS / Mega Geometry).
struct ClusterAccelerationDesc {
    u32 clusterId = 0;
    u32 pageIndex = 0;
    u32 localMeshletIndex = 0;
    u32 materialIndex = 0;
    u32 vertexOffset = 0;
    u32 vertexCount = 0;
    u32 triangleOffset = 0;
    u32 triangleCount = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    PositionQuantizationMode positionMode = PositionQuantizationMode::Unorm16;
    cyskalyr::Sphere boundingSphere{};
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
};

/// Metadata for dynamic BLAS `ALLOW_UPDATE` / fast refit (skeletal, cloth, morph targets).
struct DynamicBlasRefitDesc {
    bool allowUpdate = false;
    bool hasSkinning = false;
    bool hasMorphTargets = false;
    u32 totalDynamicVertices = 0;
    u32 totalDynamicTriangles = 0;
    u32 meshletCount = 0;
    cyskalyr::Aabb conservativeBindAabb = cyskalyr::Aabb{};
};

/// Builds a position-only API-agnostic BLAS build descriptor for the chosen LOD level.
[[nodiscard]] Result<BlasBuildDesc> buildBlasBuildDesc(const CyprismeAsset& asset,
                                                       u32 targetLodLevel = 0);

/// Same as above with options (e.g. a UV0 stream aligned with the BLAS vertices).
[[nodiscard]] Result<BlasBuildDesc> buildBlasBuildDesc(const CyprismeAsset& asset,
                                                       u32 targetLodLevel,
                                                       const BlasBuildOptions& options);

/// Builds spatially coherent cluster-group BLAS descriptors from `asset.rtMetadata` (or pages).
[[nodiscard]] std::vector<ClusterGroupBlasDesc> buildClusterGroupBlasDescs(
    const CyprismeAsset& asset);

/// Builds per-cluster CLAS descriptors across all resident pages (or a single page when specified).
[[nodiscard]] std::vector<ClusterAccelerationDesc> buildClusterAccelerationDescs(
    const CyprismeAsset& asset, u32 filterPageIndex = kInvalidId);

/// Builds dynamic BLAS refit metadata for skeletal / morph / deformable assets.
[[nodiscard]] DynamicBlasRefitDesc buildDynamicBlasRefitDesc(const CyprismeAsset& asset) noexcept;

} // namespace cyprisme
