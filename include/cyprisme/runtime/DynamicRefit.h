#pragma once

#include "cyprisme/core/Cpu.h"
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
#include "cyprisme/shared/GpuMeshlet.h"

#include <span>
#include <vector>

namespace cyprisme {

/// Reusable scratch buffer enabling ZERO dynamic allocations during dynamic refit & culling.
struct DynamicRefitScratch {
    std::vector<float> tmpX;
    std::vector<float> tmpY;
    std::vector<float> tmpZ;
    /// Face normals (xyz per triangle) used when recomputing normal cones.
    std::vector<float> tmpN;
    /// One range of points per meshlet of the page (cyskalyr::boundsOfPointRanges).
    std::vector<u32> rangeOffsets;
    std::vector<u32> rangeCounts;
    std::vector<cyskalyr::Aabb> rangeBoxes;
    std::vector<float> rangeRadiiSquared;

    void reserveForMaxMeshletVertices(std::size_t maxVerts = 256, std::size_t maxTris = 512) {
        tmpX.reserve(maxVerts);
        tmpY.reserve(maxVerts);
        tmpZ.reserve(maxVerts);
        tmpN.reserve(maxTris * 3u);
    }

    /// Room for a whole page: its meshlet count and its meshlet vertex references
    /// (`MeshletPageData::meshletVertices.size()`). Use the largest page of the asset.
    void reserveForPage(std::size_t meshletCount, std::size_t vertexReferences, std::size_t maxTris = 512) {
        reserveForMaxMeshletVertices(vertexReferences, maxTris);
        rangeOffsets.reserve(meshletCount);
        rangeCounts.reserve(meshletCount);
        rangeBoxes.reserve(meshletCount);
        rangeRadiiSquared.reserve(meshletCount);
    }
};

/// Evaluates linear-blend skinning on CPU for a page's vertices into preallocated `outPositions`.
/// Zero dynamic allocations when `outPositions.size() >= page.vertexCount`.
void evaluatePageSkinning(const CyprismeAsset& asset, const MeshletPageData& page,
                          std::span<const cyskalyr::Mat4> boneSkinMatrices,
                          std::span<cyskalyr::Vec3> outPositions) noexcept;

/// Applies weighted morph targets in-place on `positions`, indexing them with each delta's
/// `vertexIndex` as stored (zero dynamic allocations). For cooked assets (page-local deltas) use
/// `applyPageMorphTargets`.
void applyMorphTargets(std::span<const MorphTargetData> morphTargets,
                       std::span<const float> weights, std::span<cyskalyr::Vec3> positions) noexcept;

/// Applies weighted morph targets to the decoded vertices of page `pageIndex` (`positions` in the
/// page-local order of `decodePositions`). No-op for legacy assets without per-page ranges.
/// Zero dynamic allocations; cost proportional to the page's deltas.
void applyPageMorphTargets(std::span<const MorphTargetData> morphTargets,
                           std::span<const float> weights, u32 pageIndex,
                           std::span<cyskalyr::Vec3> positions) noexcept;

/// Refit of per-meshlet bounding spheres & AABBs after skeletal/cloth/morph deformation, on
/// CySkalyr's batch kernel (`boundsOfPointRanges`: every meshlet of the page in one call; the
/// instruction set is CySkalyr's choice, capped by `cysokl::setMaxCpuBackend`). The results are the
/// same bits on every machine and every instruction set.
/// Normal cones: with `recomputeNormalCones` they are rebuilt from the deformed triangles (exact,
/// conservative backface cones, same convention as the cooker; double-sided meshlets stay
/// disabled), otherwise cone culling is disabled (`cutoff = 1`). Off by default: the cone costs
/// about +250 ns per 64-triangle meshlet (~x4 the refit) and typically backface-culls 30-40 % of
/// the meshlets of a closed mesh; enable it when the GPU, not the CPU, is the bottleneck (or use
/// the GPU refit `computeMeshletBoundsAndConeFromPositions`, where it is cheap).
/// Performs ZERO dynamic allocations once `scratch` holds the largest page (`reserveForPage`).
void refitMeshletBounds(const MeshletPageData& page, std::span<const cyskalyr::Vec3> deformedPositions,
                        std::span<gpu::GpuMeshletBounds> outBounds,
                        std::span<cyskalyr::Aabb> outAabbs, DynamicRefitScratch& scratch,
                        bool recomputeNormalCones = false) noexcept;

/// The former signature: `backend` is ignored (CySkalyr chooses the instruction set).
[[deprecated("the backend is CySkalyr's choice: call refitMeshletBounds without CpuBackend; removed in 0.5")]]
void refitMeshletBounds(const MeshletPageData& page, std::span<const cyskalyr::Vec3> deformedPositions,
                        std::span<gpu::GpuMeshletBounds> outBounds,
                        std::span<cyskalyr::Aabb> outAabbs, DynamicRefitScratch& scratch,
                        CpuBackend backend, bool recomputeNormalCones = false) noexcept;

/// SIMD-accelerated batch frustum + normal-cone culling of meshlet bounds.
/// Writes 1 (visible) or 0 (culled) into `outVisibleMask` (zero dynamic allocations).
void cullMeshletsBatch(std::span<const gpu::GpuMeshletBounds> bounds, const cyskalyr::Frustum& frustum,
                       const cyskalyr::Vec3& cameraLocalPos, bool enableConeCull,
                       std::span<u8> outVisibleMask,
                       CpuBackend backend = CpuBackend::automatic) noexcept;

/// Same test as `cullMeshletsBatch`, but writes the indices of the visible meshlets (ascending,
/// compacted) into `outVisibleIndices` and returns how many were written. This is the form a
/// renderer consumes directly (indirect draw / task lists). Processes at most
/// `min(bounds.size(), outVisibleIndices.size())` meshlets; zero dynamic allocations.
[[nodiscard]] std::size_t cullMeshletsBatchCompact(std::span<const gpu::GpuMeshletBounds> bounds,
                                                   const cyskalyr::Frustum& frustum,
                                                   const cyskalyr::Vec3& cameraLocalPos, bool enableConeCull,
                                                   std::span<u32> outVisibleIndices,
                                                   CpuBackend backend = CpuBackend::automatic) noexcept;

} // namespace cyprisme
