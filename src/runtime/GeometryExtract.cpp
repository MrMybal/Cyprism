#include "cyprisme/runtime/GeometryExtract.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>
#include <vector>

namespace cyprisme {
namespace {

struct WeldKey {
    i64 x = 0;
    i64 y = 0;
    i64 z = 0;

    bool operator<(const WeldKey& o) const noexcept {
        return std::tie(x, y, z) < std::tie(o.x, o.y, o.z);
    }
};

[[nodiscard]] WeldKey makeWeldKey(const Vec3& p, double invEps) noexcept {
    return {
        static_cast<i64>(std::llround(static_cast<double>(p.x) * invEps)),
        static_cast<i64>(std::llround(static_cast<double>(p.y) * invEps)),
        static_cast<i64>(std::llround(static_cast<double>(p.z) * invEps)),
    };
}

struct ClusterSelectionItem {
    const MeshletPageData* page = nullptr;
    u32 localMeshletIndex = 0;
};

[[nodiscard]] std::vector<ClusterSelectionItem> collectClustersAtLod(const CyprismeAsset& asset,
                                                                     u32 targetLod) {
    std::vector<ClusterSelectionItem> items;
    const u32 clampedLod = std::min(targetLod, asset.maxLodLevel);
    if (!asset.dagNodes.empty()) {
        for (const auto& node : asset.dagNodes) {
            if (node.lodLevel != clampedLod) {
                continue;
            }
            const auto* page = asset.findResidentPage(node.pageIndex);
            if (!page || node.childOffset >= page->meshlets.size()) {
                continue;
            }
            items.push_back({page, node.childOffset});
        }
    } else {
        for (const auto& page : asset.pages) {
            for (u32 mi = 0; mi < static_cast<u32>(page.meshlets.size()); ++mi) {
                items.push_back({&page, mi});
            }
        }
    }
    return items;
}

[[nodiscard]] std::vector<ClusterSelectionItem> collectClustersByDagError(
    const CyprismeAsset& asset, float maxGeometricError) {
    if (asset.dagNodes.empty()) {
        return collectClustersAtLod(asset, 0u);
    }
    std::vector<ClusterSelectionItem> items;
    const float tau = std::max(0.0f, maxGeometricError);
    for (const auto& node : asset.dagNodes) {
        if (node.error <= tau && node.parentError > tau) {
            const auto* page = asset.findResidentPage(node.pageIndex);
            if (page && node.childOffset < page->meshlets.size()) {
                items.push_back({page, node.childOffset});
            }
        }
    }
    return items;
}

[[nodiscard]] std::vector<ClusterSelectionItem> collectClustersByTriangleBudget(
    const CyprismeAsset& asset, u32 maxTriangles) {
    if (asset.dagNodes.empty()) {
        return collectClustersAtLod(asset, 0u);
    }
    // Find finest error threshold whose cut fits within `maxTriangles` (or coarsest available cut).
    std::vector<float> candidateErrors;
    candidateErrors.push_back(0.0f);
    for (const auto& node : asset.dagNodes) {
        if (std::isfinite(node.error)) {
            candidateErrors.push_back(node.error);
        }
    }
    std::sort(candidateErrors.begin(), candidateErrors.end());
    candidateErrors.erase(std::unique(candidateErrors.begin(), candidateErrors.end()),
                          candidateErrors.end());

    std::vector<ClusterSelectionItem> best;
    for (float err : candidateErrors) {
        auto cut = collectClustersByDagError(asset, err);
        u64 tris = 0;
        for (const auto& item : cut) {
            tris += item.page->meshlets[item.localMeshletIndex].triangleCount;
        }
        best = std::move(cut);
        if (tris <= maxTriangles) {
            break;
        }
    }
    return best;
}

void buildSubmeshRanges(const std::vector<u16>& triMats, const std::vector<SurfaceFlags>& triFlags,
                        std::vector<ExtractedSubmeshRange>& outRanges) {
    outRanges.clear();
    const u32 triCount = static_cast<u32>(triMats.size());
    u32 i = 0;
    while (i < triCount) {
        const u16 mat = triMats[i];
        const SurfaceFlags sf = triFlags[i];
        const u32 start = i;
        while (i < triCount && triMats[i] == mat && triFlags[i] == sf) {
            ++i;
        }
        outRanges.push_back({static_cast<u32>(mat), sf, start, i - start});
    }
}

} // namespace

Result<ExtractedGeometry> extractCollisionSource(const CyprismeAsset& asset,
                                                 const CollisionExtractOptions& options) {
    ExtractedGeometry out{};
    out.localAabb = Aabb3f::empty();

    const bool useProxy = (options.sourceMode == CollisionSourceMode::CookedCollisionProxy &&
                           !asset.collisionProxy.empty());

    if (options.sourceMode == CollisionSourceMode::CookedCollisionProxy &&
        asset.collisionProxy.empty() && !options.fallbackToBaseIfProxyMissing) {
        return Result<ExtractedGeometry>::error(StatusCode::NotFound,
                                                "Asset does not contain a CollisionProxy");
    }

    const double invEps = (options.weldEpsilon > 0.0f) ? (1.0 / static_cast<double>(options.weldEpsilon))
                                                       : 1e4;
    std::map<WeldKey, u32> weldTable;

    auto emitVertex = [&](const Vec3& p) -> u32 {
        if (!options.weldClusterSeams) {
            const u32 id = static_cast<u32>(out.positions.size());
            out.positions.push_back(p);
            out.localAabb.expand(p);
            return id;
        }
        const WeldKey key = makeWeldKey(p, invEps);
        auto it = weldTable.find(key);
        if (it != weldTable.end()) {
            return it->second;
        }
        const u32 id = static_cast<u32>(out.positions.size());
        weldTable.emplace(key, id);
        out.positions.push_back(p);
        out.localAabb.expand(p);
        return id;
    };

    auto emitTriangle = [&](const Vec3& p0, const Vec3& p1, const Vec3& p2, u16 matId,
                            SurfaceFlags sf) {
        if (hasFlag(sf, SurfaceFlags::RenderOnly) || !hasFlag(sf, SurfaceFlags::BlocksCollision)) {
            return;
        }
        const u32 i0 = emitVertex(p0);
        const u32 i1 = emitVertex(p1);
        const u32 i2 = emitVertex(p2);
        if (i0 == i1 || i1 == i2 || i2 == i0) {
            return;
        }
        out.indices.push_back(i0);
        out.indices.push_back(i1);
        out.indices.push_back(i2);
        out.triangleMaterialIds.push_back(matId);
        out.triangleFlags.push_back(sf);
    };

    if (useProxy) {
        const auto& proxy = asset.collisionProxy;
        const std::size_t triCount = proxy.indices.size() / 3u;
        for (std::size_t t = 0; t < triCount; ++t) {
            const u32 a = proxy.indices[t * 3u + 0u];
            const u32 b = proxy.indices[t * 3u + 1u];
            const u32 c = proxy.indices[t * 3u + 2u];
            if (a >= proxy.positions.size() || b >= proxy.positions.size() ||
                c >= proxy.positions.size()) {
                continue;
            }
            const u16 matId =
                t < proxy.triangleMaterialIds.size() ? proxy.triangleMaterialIds[t] : 0u;
            const SurfaceFlags sf =
                t < proxy.triangleFlags.size() ? proxy.triangleFlags[t]
                                               : SurfaceFlags::DefaultOpaque;
            emitTriangle(proxy.positions[a], proxy.positions[b], proxy.positions[c], matId, sf);
        }
    } else {
        std::vector<ClusterSelectionItem> items;
        switch (options.sourceMode) {
        case CollisionSourceMode::DagErrorTarget:
            items = collectClustersByDagError(asset, options.maxGeometricError);
            break;
        case CollisionSourceMode::DagTriangleBudget:
            items = collectClustersByTriangleBudget(asset, options.maxTriangles);
            break;
        case CollisionSourceMode::BaseLod0:
        case CollisionSourceMode::CookedCollisionProxy:
        default:
            items = collectClustersAtLod(asset, 0u);
            break;
        }

        // Deterministic sort by (materialIndex, flags) for clean submesh ranges
        std::stable_sort(items.begin(), items.end(),
                         [](const ClusterSelectionItem& a, const ClusterSelectionItem& b) {
                             const auto& ma = a.page->meshlets[a.localMeshletIndex];
                             const auto& mb = b.page->meshlets[b.localMeshletIndex];
                             if (ma.materialIndex != mb.materialIndex) {
                                 return ma.materialIndex < mb.materialIndex;
                             }
                             return ma.flags < mb.flags;
                         });

        for (const auto& item : items) {
            const auto& page = *item.page;
            const auto& m = page.meshlets[item.localMeshletIndex];
            const SurfaceFlags sf = static_cast<SurfaceFlags>(m.flags);
            if (hasFlag(sf, SurfaceFlags::RenderOnly) ||
                !hasFlag(sf, SurfaceFlags::BlocksCollision)) {
                continue;
            }
            for (u32 t = 0; t < m.triangleCount; ++t) {
                const u8 l0 = page.meshletTriangles[m.triangleOffset + t * 3u + 0u];
                const u8 l1 = page.meshletTriangles[m.triangleOffset + t * 3u + 1u];
                const u8 l2 = page.meshletTriangles[m.triangleOffset + t * 3u + 2u];
                const u32 v0 = page.meshletVertices[m.vertexOffset + l0];
                const u32 v1 = page.meshletVertices[m.vertexOffset + l1];
                const u32 v2 = page.meshletVertices[m.vertexOffset + l2];
                emitTriangle(asset.decodePosition(page, v0), asset.decodePosition(page, v1),
                             asset.decodePosition(page, v2), static_cast<u16>(m.materialIndex), sf);
            }
        }
    }

    if (options.computeWorldPositions) {
        out.worldPositions.resize(out.positions.size());
        for (std::size_t i = 0; i < out.positions.size(); ++i) {
            out.worldPositions[i] =
                WorldPos::fromVec3d(transformPoint(options.worldTransform, out.positions[i]));
        }
    }

    buildSubmeshRanges(out.triangleMaterialIds, out.triangleFlags, out.submeshRanges);
    return out;
}

Result<ExtractedVisibilityGeometry> extractVisibilityGeometry(
    const CyprismeAsset& asset, const VisibilityExtractOptions& options) {
    ExtractedVisibilityGeometry out{};
    out.localAabb = Aabb3f::empty();

    const bool useProxy = (options.sourceMode == VisibilitySourceMode::VisibilityProxy &&
                           !asset.visibilityProxy.empty());

    if (options.sourceMode == VisibilitySourceMode::VisibilityProxy &&
        asset.visibilityProxy.empty() && !options.fallbackToBaseIfProxyMissing) {
        return Result<ExtractedVisibilityGeometry>::error(
            StatusCode::NotFound, "Asset does not contain a VisibilityProxy");
    }

    const double invEps = (options.weldEpsilon > 0.0f) ? (1.0 / static_cast<double>(options.weldEpsilon))
                                                       : 1e4;
    std::map<WeldKey, u32> weldTable;

    auto emitVertex = [&](const Vec3& p) -> u32 {
        if (!options.weldClusterSeams) {
            const u32 id = static_cast<u32>(out.positions.size());
            out.positions.push_back(p);
            out.localAabb.expand(p);
            return id;
        }
        const WeldKey key = makeWeldKey(p, invEps);
        auto it = weldTable.find(key);
        if (it != weldTable.end()) {
            return it->second;
        }
        const u32 id = static_cast<u32>(out.positions.size());
        weldTable.emplace(key, id);
        out.positions.push_back(p);
        out.localAabb.expand(p);
        return id;
    };

    auto emitVisTriangle = [&](const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec2& uv0,
                               const Vec2& uv1, const Vec2& uv2, bool hasUv, u16 matId,
                               SurfaceFlags sf) {
        if (!hasFlag(sf, SurfaceFlags::BlocksVisibility)) {
            return;
        }
        const u32 i0 = emitVertex(p0);
        const u32 i1 = emitVertex(p1);
        const u32 i2 = emitVertex(p2);
        if (i0 == i1 || i1 == i2 || i2 == i0) {
            return;
        }
        const u32 triIndex = static_cast<u32>(out.triangleMaterialIds.size());
        out.indices.push_back(i0);
        out.indices.push_back(i1);
        out.indices.push_back(i2);
        out.triangleMaterialIds.push_back(matId);
        out.triangleFlags.push_back(sf);

        if (options.includeAlphaTestUvs && hasUv && hasFlag(sf, SurfaceFlags::AlphaTested)) {
            out.alphaTestTriangles.push_back({triIndex, matId, uv0, uv1, uv2});
        }
        if (options.includeFaceNormals) {
            out.faceNormals.push_back(normalizeSafe(cross(p1 - p0, p2 - p0), {0.0f, 1.0f, 0.0f}));
        }
    };

    if (useProxy) {
        const auto& proxy = asset.visibilityProxy;
        const bool proxyHasUv = proxy.uv0.size() == proxy.positions.size();
        const std::size_t triCount = proxy.indices.size() / 3u;
        for (std::size_t t = 0; t < triCount; ++t) {
            const u32 a = proxy.indices[t * 3u + 0u];
            const u32 b = proxy.indices[t * 3u + 1u];
            const u32 c = proxy.indices[t * 3u + 2u];
            if (a >= proxy.positions.size() || b >= proxy.positions.size() ||
                c >= proxy.positions.size()) {
                continue;
            }
            const u16 matId =
                t < proxy.triangleMaterialIds.size() ? proxy.triangleMaterialIds[t] : 0u;
            const SurfaceFlags sf =
                t < proxy.triangleFlags.size() ? proxy.triangleFlags[t]
                                               : SurfaceFlags::DefaultOpaque;
            emitVisTriangle(proxy.positions[a], proxy.positions[b], proxy.positions[c],
                            proxyHasUv ? proxy.uv0[a] : Vec2{},
                            proxyHasUv ? proxy.uv0[b] : Vec2{},
                            proxyHasUv ? proxy.uv0[c] : Vec2{}, proxyHasUv, matId, sf);
        }
    } else {
        const u32 lod = (options.sourceMode == VisibilitySourceMode::DagLevel) ? options.dagLevel : 0u;
        auto items = collectClustersAtLod(asset, lod);
        std::stable_sort(items.begin(), items.end(),
                         [](const ClusterSelectionItem& a, const ClusterSelectionItem& b) {
                             const auto& ma = a.page->meshlets[a.localMeshletIndex];
                             const auto& mb = b.page->meshlets[b.localMeshletIndex];
                             if (ma.materialIndex != mb.materialIndex) {
                                 return ma.materialIndex < mb.materialIndex;
                             }
                             return ma.flags < mb.flags;
                         });

        for (const auto& item : items) {
            const auto& page = *item.page;
            const auto& m = page.meshlets[item.localMeshletIndex];
            const SurfaceFlags sf = static_cast<SurfaceFlags>(m.flags);
            if (!hasFlag(sf, SurfaceFlags::BlocksVisibility)) {
                continue;
            }
            const bool canReadUv = page.hasAttributes && hasFlag(sf, SurfaceFlags::AlphaTested);
            for (u32 t = 0; t < m.triangleCount; ++t) {
                const u8 l0 = page.meshletTriangles[m.triangleOffset + t * 3u + 0u];
                const u8 l1 = page.meshletTriangles[m.triangleOffset + t * 3u + 1u];
                const u8 l2 = page.meshletTriangles[m.triangleOffset + t * 3u + 2u];
                const u32 v0 = page.meshletVertices[m.vertexOffset + l0];
                const u32 v1 = page.meshletVertices[m.vertexOffset + l1];
                const u32 v2 = page.meshletVertices[m.vertexOffset + l2];
                emitVisTriangle(asset.decodePosition(page, v0), asset.decodePosition(page, v1),
                                asset.decodePosition(page, v2),
                                canReadUv ? asset.decodeUv0(page, v0) : Vec2{},
                                canReadUv ? asset.decodeUv0(page, v1) : Vec2{},
                                canReadUv ? asset.decodeUv0(page, v2) : Vec2{}, canReadUv,
                                static_cast<u16>(m.materialIndex), sf);
            }
        }
    }

    buildSubmeshRanges(out.triangleMaterialIds, out.triangleFlags, out.submeshRanges);
    return out;
}

} // namespace cyprisme
