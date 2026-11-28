#pragma once

#include "cyprisme/core/Cpu.h"
#include "cyprisme/core/Types.h"
#include "cyprisme/math/Bounds.h"
#include "cyprisme/math/Vectors.h"
#include "cyprisme/runtime/Asset.h"
#include "cyprisme/shared/GpuMeshlet.h"

#include <span>
#include <vector>

namespace cyprisme {

/// Reusable scratch buffer enabling ZERO dynamic allocations during dynamic refit & culling.
struct DynamicRefitScratch {
    std::vector<float> tmpX;
    std::vector<float> tmpY;
    std::vector<float> tmpZ;

    void reserveForMaxMeshletVertices(std::size_t maxVerts = 256) {
        tmpX.reserve(maxVerts);
        tmpY.reserve(maxVerts);
        tmpZ.reserve(maxVerts);
    }
};

/// Evaluates linear-blend skinning on CPU for a page's vertices into preallocated `outPositions`.
/// Zero dynamic allocations when `outPositions.size() >= page.vertexCount`.
void evaluatePageSkinning(const CyprismeAsset& asset, const MeshletPageData& page,
                          std::span<const Mat4> boneSkinMatrices,
                          std::span<Vec3> outPositions) noexcept;

/// Applies weighted morph targets in-place on `positions` (zero dynamic allocations).
void applyMorphTargets(std::span<const MorphTargetData> morphTargets,
                       std::span<const float> weights, std::span<Vec3> positions) noexcept;

/// SIMD-accelerated refit of per-meshlet bounding spheres & AABBs after skeletal/cloth/morph deformation.
/// Performs ZERO dynamic allocations when `scratch` is preallocated (`reserveForMaxMeshletVertices`).
void refitMeshletBounds(const MeshletPageData& page, std::span<const Vec3> deformedPositions,
                        std::span<gpu::GpuMeshletBounds> outBounds,
                        std::span<Aabb3f> outAabbs, DynamicRefitScratch& scratch,
                        CpuBackend backend = CpuBackend::automatic) noexcept;

/// SIMD-accelerated batch frustum + normal-cone culling of meshlet bounds.
/// Writes 1 (visible) or 0 (culled) into `outVisibleMask` (zero dynamic allocations).
void cullMeshletsBatch(std::span<const gpu::GpuMeshletBounds> bounds, const FrustumPlanes& frustum,
                       const Vec3& cameraLocalPos, bool enableConeCull,
                       std::span<u8> outVisibleMask,
                       CpuBackend backend = CpuBackend::automatic) noexcept;

/// Same test as `cullMeshletsBatch`, but writes the indices of the visible meshlets (ascending,
/// compacted) into `outVisibleIndices` and returns how many were written. This is the form a
/// renderer consumes directly (indirect draw / task lists). Processes at most
/// `min(bounds.size(), outVisibleIndices.size())` meshlets; zero dynamic allocations.
[[nodiscard]] std::size_t cullMeshletsBatchCompact(std::span<const gpu::GpuMeshletBounds> bounds,
                                                   const FrustumPlanes& frustum,
                                                   const Vec3& cameraLocalPos, bool enableConeCull,
                                                   std::span<u32> outVisibleIndices,
                                                   CpuBackend backend = CpuBackend::automatic) noexcept;

} // namespace cyprisme
