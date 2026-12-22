#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Vec3.h>
#include <cyskalyr/linear/Mat4.h>
#include <cyskalyr/linear/Quat.h>
#include <cyskalyr/linear/Vec2.h>
#include <cyskalyr/linear/Vec4.h>
#include "cyprisme/runtime/Asset.h"

#include <vector>

namespace cyprisme {

enum class CollisionSourceMode : u8 {
    BaseLod0 = 0,
    DagErrorTarget = 1,
    DagTriangleBudget = 2,
    CookedCollisionProxy = 3,
};

struct CollisionExtractOptions {
    CollisionSourceMode sourceMode = CollisionSourceMode::BaseLod0;
    /// Used when `sourceMode == DagErrorTarget` (local-space geometric error ceiling, cm).
    float maxGeometricError = 5.0f;
    /// Used when `sourceMode == DagTriangleBudget`.
    u32 maxTriangles = 4096u;
    /// Weld cluster seam vertices to produce a closed, manifold mesh for physics cooking (Cyphys).
    bool weldClusterSeams = true;
    /// Quantization tolerance used for seam welding (cm).
    float weldEpsilon = 1e-2f;
    /// If true, falls back to BaseLod0 if `CookedCollisionProxy` is requested but absent.
    bool fallbackToBaseIfProxyMissing = true;
    /// Optional LWC double-precision world transform to populate `worldPositions`.
    bool computeWorldPositions = false;
    cyskalyr::DMat4 worldTransform = cyskalyr::DMat4::identity();
};

struct ExtractedSubmeshRange {
    u32 materialIndex = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    u32 firstTriangle = 0;
    u32 triangleCount = 0;
};

struct ExtractedGeometry {
    std::vector<cyskalyr::Vec3> positions;
    /// Populated only when `CollisionExtractOptions::computeWorldPositions == true`.
    std::vector<cyskalyr::DVec3> worldPositions;
    std::vector<u32> indices;
    std::vector<u16> triangleMaterialIds;
    std::vector<SurfaceFlags> triangleFlags;
    std::vector<ExtractedSubmeshRange> submeshRanges;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
};

enum class VisibilitySourceMode : u8 {
    ExactRenderLod0 = 0,
    DagLevel = 1,
    VisibilityProxy = 2,
};

struct VisibilityExtractOptions {
    VisibilitySourceMode sourceMode = VisibilitySourceMode::ExactRenderLod0;
    u32 dagLevel = 0;
    bool weldClusterSeams = true;
    /// Quantization tolerance used for seam welding (cm).
    float weldEpsilon = 1e-2f;
    bool fallbackToBaseIfProxyMissing = true;
    /// Extracts UV0 ONLY for triangles marked `SurfaceFlags::AlphaTested` (zero overhead on opaque).
    bool includeAlphaTestUvs = true;
    /// Computes unit geometric face normals per triangle.
    bool includeFaceNormals = false;
};

struct AlphaTestTriangleUv {
    u32 triangleIndex = 0;
    u16 materialSlotId = 0;
    cyskalyr::Vec2 uv0{0.0f, 0.0f};
    cyskalyr::Vec2 uv1{0.0f, 0.0f};
    cyskalyr::Vec2 uv2{0.0f, 0.0f};
};

struct ExtractedVisibilityGeometry {
    std::vector<cyskalyr::Vec3> positions;
    std::vector<u32> indices;
    std::vector<u16> triangleMaterialIds;
    std::vector<SurfaceFlags> triangleFlags;
    /// Populated ONLY for `AlphaTested` triangles when `includeAlphaTestUvs == true`.
    std::vector<AlphaTestTriangleUv> alphaTestTriangles;
    /// Populated when `includeFaceNormals == true` (1 unit normal per triangle).
    std::vector<cyskalyr::Vec3> faceNormals;
    std::vector<ExtractedSubmeshRange> submeshRanges;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
};

struct TriangleVisitOptions {
    SurfaceFlags requiredFlags = SurfaceFlags::None;
    bool excludeRenderOnly = false;
    bool preferCollisionProxy = false;
    bool preferVisibilityProxy = false;
    bool includeAlphaTestUvs = false;
    /// Level of the cluster DAG; past the last one, the last one (as every other extraction).
    u32 lodLevel = 0;
};

struct TriangleView {
    cyskalyr::Vec3 p0{0.0f, 0.0f, 0.0f};
    cyskalyr::Vec3 p1{0.0f, 0.0f, 0.0f};
    cyskalyr::Vec3 p2{0.0f, 0.0f, 0.0f};
    cyskalyr::Vec2 uv0{0.0f, 0.0f};
    cyskalyr::Vec2 uv1{0.0f, 0.0f};
    cyskalyr::Vec2 uv2{0.0f, 0.0f};
    u16 materialSlotId = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    bool hasUvs = false;
};

/// Extracts clean, filtered, seam-welded collision source geometry for external physics engines (`Cyphys`).
[[nodiscard]] Result<ExtractedGeometry> extractCollisionSource(
    const CyprismeAsset& asset, const CollisionExtractOptions& options = {});

/// Extracts visibility-trace geometry (camera/shots/picking/audio occlusion) with selective alpha-test UVs.
[[nodiscard]] Result<ExtractedVisibilityGeometry> extractVisibilityGeometry(
    const CyprismeAsset& asset, const VisibilityExtractOptions& options = {});

/// Zero-copy streaming triangle visitor feeding external builders directly without intermediate allocations.
template <typename Callback>
u64 visitTriangles(const CyprismeAsset& asset, const TriangleVisitOptions& options,
                   Callback&& callback) {
    const auto passesFilter = [&options](SurfaceFlags sf) noexcept -> bool {
        if (options.excludeRenderOnly && hasFlag(sf, SurfaceFlags::RenderOnly)) {
            return false;
        }
        if (options.requiredFlags != SurfaceFlags::None && !hasFlag(sf, options.requiredFlags)) {
            return false;
        }
        return true;
    };

    u64 emitted = 0;

    // Optional proxy fast path
    const ProxyMeshData* proxy = nullptr;
    if (options.preferCollisionProxy && !asset.collisionProxy.empty()) {
        proxy = &asset.collisionProxy;
    } else if (options.preferVisibilityProxy && !asset.visibilityProxy.empty()) {
        proxy = &asset.visibilityProxy;
    }
    if (proxy) {
        const std::size_t triCount = proxy->indices.size() / 3u;
        const bool proxyHasUv = proxy->uv0.size() == proxy->positions.size();
        for (std::size_t t = 0; t < triCount; ++t) {
            const SurfaceFlags sf = t < proxy->triangleFlags.size() ? proxy->triangleFlags[t]
                                                                    : SurfaceFlags::DefaultOpaque;
            if (!passesFilter(sf)) {
                continue;
            }
            const u32 i0 = proxy->indices[t * 3u + 0u];
            const u32 i1 = proxy->indices[t * 3u + 1u];
            const u32 i2 = proxy->indices[t * 3u + 2u];
            if (i0 >= proxy->positions.size() || i1 >= proxy->positions.size() ||
                i2 >= proxy->positions.size()) {
                continue;
            }
            TriangleView tv{};
            tv.p0 = proxy->positions[i0];
            tv.p1 = proxy->positions[i1];
            tv.p2 = proxy->positions[i2];
            tv.materialSlotId =
                t < proxy->triangleMaterialIds.size() ? proxy->triangleMaterialIds[t] : 0u;
            tv.surfaceFlags = sf;
            if (options.includeAlphaTestUvs && proxyHasUv &&
                hasFlag(sf, SurfaceFlags::AlphaTested)) {
                tv.uv0 = proxy->uv0[i0];
                tv.uv1 = proxy->uv0[i1];
                tv.uv2 = proxy->uv0[i2];
                tv.hasUvs = true;
            }
            callback(tv);
            ++emitted;
        }
        return emitted;
    }

    // Iterate over resident pages matching the requested LOD level
    const auto emitMeshlet = [&](const MeshletPageData& page, const gpu::GpuMeshlet& m) {
        const SurfaceFlags sf = static_cast<SurfaceFlags>(m.flags);
        if (!passesFilter(sf)) {
            return;
        }
        const bool wantUvs = options.includeAlphaTestUvs && page.hasAttributes &&
                             hasFlag(sf, SurfaceFlags::AlphaTested);
        for (u32 t = 0; t < m.triangleCount; ++t) {
            const u8 l0 = page.meshletTriangles[m.triangleOffset + t * 3u + 0u];
            const u8 l1 = page.meshletTriangles[m.triangleOffset + t * 3u + 1u];
            const u8 l2 = page.meshletTriangles[m.triangleOffset + t * 3u + 2u];
            const u32 v0 = page.meshletVertices[m.vertexOffset + l0];
            const u32 v1 = page.meshletVertices[m.vertexOffset + l1];
            const u32 v2 = page.meshletVertices[m.vertexOffset + l2];
            TriangleView tv{};
            tv.p0 = asset.decodePosition(page, v0);
            tv.p1 = asset.decodePosition(page, v1);
            tv.p2 = asset.decodePosition(page, v2);
            tv.materialSlotId = static_cast<u16>(m.materialIndex);
            tv.surfaceFlags = sf;
            if (wantUvs) {
                tv.uv0 = asset.decodeUv0(page, v0);
                tv.uv1 = asset.decodeUv0(page, v1);
                tv.uv2 = asset.decodeUv0(page, v2);
                tv.hasUvs = true;
            }
            callback(tv);
            ++emitted;
        }
    };

    if (!asset.dagNodes.empty()) {
        const u32 lod = options.lodLevel < asset.maxLodLevel ? options.lodLevel : asset.maxLodLevel;
        for (const auto& node : asset.dagNodes) {
            if (!isNodeAtLod(node, lod)) {
                continue;
            }
            const auto* page = asset.findResidentPage(node.pageIndex);
            if (!page || node.childOffset >= page->meshlets.size()) {
                continue;
            }
            emitMeshlet(*page, page->meshlets[node.childOffset]);
        }
    } else {
        for (const auto& page : asset.pages) {
            for (const auto& m : page.meshlets) {
                emitMeshlet(page, m);
            }
        }
    }

    return emitted;
}

} // namespace cyprisme
