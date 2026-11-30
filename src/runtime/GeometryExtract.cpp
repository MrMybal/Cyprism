#include "cyprisme/runtime/GeometryExtract.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace cyprisme {
namespace sk = cyskalyr;

namespace {

/// Below this length (cm) a vector has no direction: the threshold of the former normalizeSafe.
constexpr float kMinDirectionLength = 1.0e-10f;

/// Inverse of the weld cell used when the caller passes weldEpsilon <= 0 (1 / 0.01 cm).
constexpr double kFallbackWeldInverse = 1.0e2;

struct WeldKey {
    i64 x = 0;
    i64 y = 0;
    i64 z = 0;

    bool operator==(const WeldKey& o) const noexcept {
        return x == o.x && y == o.y && z == o.z;
    }
};

/// Open-addressing weld table (linear probing, power-of-two capacity). Ids are assigned in
/// first-insertion order, exactly like the previous ordered map, at O(1) per lookup.
class WeldTable {
public:
    void reserve(std::size_t expectedKeys) {
        std::size_t cap = 64u;
        while (cap < expectedKeys * 2u) {
            cap <<= 1u;
        }
        if (cap > slots_.size()) {
            rehash(cap);
        }
    }

    /// Returns the id stored for `key`, inserting `newId` if absent (`inserted` reports which).
    u32 findOrInsert(const WeldKey& key, u32 newId, bool& inserted) {
        if ((count_ + 1u) * 2u > slots_.size()) {
            rehash(slots_.empty() ? 64u : slots_.size() * 2u);
        }
        const std::size_t mask = slots_.size() - 1u;
        std::size_t i = hashKey(key) & mask;
        while (true) {
            Slot& slot = slots_[i];
            if (slot.id == kEmpty) {
                slot.key = key;
                slot.id = newId;
                ++count_;
                inserted = true;
                return newId;
            }
            if (slot.key == key) {
                inserted = false;
                return slot.id;
            }
            i = (i + 1u) & mask;
        }
    }

private:
    static constexpr u32 kEmpty = 0xFFFFFFFFu;
    struct Slot {
        WeldKey key{};
        u32 id = kEmpty;
    };

    static std::size_t hashKey(const WeldKey& k) noexcept {
        u64 h = static_cast<u64>(k.x) * 0x9E3779B97F4A7C15ull;
        h ^= static_cast<u64>(k.y) * 0xC2B2AE3D27D4EB4Full + (h << 6u) + (h >> 2u);
        h ^= static_cast<u64>(k.z) * 0x165667B19E3779F9ull + (h << 6u) + (h >> 2u);
        h ^= h >> 29u;
        return static_cast<std::size_t>(h);
    }

    void rehash(std::size_t newCap) {
        std::vector<Slot> old = std::move(slots_);
        slots_.assign(newCap, Slot{});
        count_ = 0;
        for (const Slot& s : old) {
            if (s.id != kEmpty) {
                bool ins = false;
                (void)findOrInsert(s.key, s.id, ins);
            }
        }
    }

    std::vector<Slot> slots_;
    std::size_t count_ = 0;
};

/// Round half away from zero (cyskalyr::round, exact). NaN and |x| >= 9.2e18 do not fit an i64:
/// they saturate, instead of the unspecified result of std::llround.
[[nodiscard]] inline i64 roundHalfAwayFromZero(double x) noexcept {
    if (!(sk::abs(x) < 9.2e18)) {
        return x > 0.0 ? std::numeric_limits<i64>::max() : std::numeric_limits<i64>::min();
    }
    return static_cast<i64>(sk::round(x));
}

[[nodiscard]] WeldKey makeWeldKey(const cyskalyr::Vec3& p, double invEps) noexcept {
    return {
        roundHalfAwayFromZero(static_cast<double>(p.x) * invEps),
        roundHalfAwayFromZero(static_cast<double>(p.y) * invEps),
        roundHalfAwayFromZero(static_cast<double>(p.z) * invEps),
    };
}

[[nodiscard]] const MeshletPageData* residentPage(const CyprismeAsset& asset,
                                                 const std::vector<const MeshletPageData*>& lut,
                                                 u32 pageIndex) noexcept {
    return pageIndex < lut.size() ? lut[pageIndex] : asset.findResidentPage(pageIndex);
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
        std::vector<const MeshletPageData*> lut;
        buildResidentPageLookup(asset, lut);
        for (const auto& node : asset.dagNodes) {
            if (node.lodLevel != clampedLod) {
                continue;
            }
            const auto* page = residentPage(asset, lut, node.pageIndex);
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
    std::vector<const MeshletPageData*> lut;
    buildResidentPageLookup(asset, lut);
    const float tau = std::max(0.0f, maxGeometricError);
    for (const auto& node : asset.dagNodes) {
        if (node.error <= tau && node.parentError > tau) {
            const auto* page = residentPage(asset, lut, node.pageIndex);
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
        if (sk::isFinite(node.error)) {
            candidateErrors.push_back(node.error);
        }
    }
    std::sort(candidateErrors.begin(), candidateErrors.end());
    candidateErrors.erase(std::unique(candidateErrors.begin(), candidateErrors.end()),
                          candidateErrors.end());

    // Cut triangle count is non-increasing in the error threshold, so binary-search the finest
    // threshold that fits instead of rebuilding a full cut for every candidate (O(N log N)).
    std::vector<const MeshletPageData*> lut;
    buildResidentPageLookup(asset, lut);
    const auto cutTriangles = [&](float tau) noexcept {
        u64 tris = 0;
        for (const auto& node : asset.dagNodes) {
            if (node.error <= tau && node.parentError > tau) {
                const auto* page = residentPage(asset, lut, node.pageIndex);
                if (page && node.childOffset < page->meshlets.size()) {
                    tris += page->meshlets[node.childOffset].triangleCount;
                }
            }
        }
        return tris;
    };
    std::size_t lo = 0;
    std::size_t hi = candidateErrors.size() - 1u; // coarsest cut is the fallback
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2u;
        if (cutTriangles(candidateErrors[mid]) <= maxTriangles) {
            hi = mid;
        } else {
            lo = mid + 1u;
        }
    }
    return collectClustersByDagError(asset, candidateErrors[lo]);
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
    out.localAabb = cyskalyr::Aabb{};

    const bool useProxy = (options.sourceMode == CollisionSourceMode::CookedCollisionProxy &&
                           !asset.collisionProxy.empty());

    if (options.sourceMode == CollisionSourceMode::CookedCollisionProxy &&
        asset.collisionProxy.empty() && !options.fallbackToBaseIfProxyMissing) {
        return Result<ExtractedGeometry>::error(StatusCode::NotFound,
                                                "Asset does not contain a CollisionProxy");
    }

    const double invEps = (options.weldEpsilon > 0.0f) ? (1.0 / static_cast<double>(options.weldEpsilon))
                                                       : kFallbackWeldInverse;
    WeldTable weldTable;

    auto emitVertex = [&](const cyskalyr::Vec3& p) -> u32 {
        if (!options.weldClusterSeams) {
            const u32 id = static_cast<u32>(out.positions.size());
            out.positions.push_back(p);
            out.localAabb.expand(p);
            return id;
        }
        const WeldKey key = makeWeldKey(p, invEps);
        bool inserted = false;
        const u32 id =
            weldTable.findOrInsert(key, static_cast<u32>(out.positions.size()), inserted);
        if (inserted) {
            out.positions.push_back(p);
            out.localAabb.expand(p);
        }
        return id;
    };

    auto emitTriangle = [&](const cyskalyr::Vec3& p0, const cyskalyr::Vec3& p1, const cyskalyr::Vec3& p2, u16 matId,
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

        u64 totalTris = 0;
        for (const auto& item : items) {
            totalTris += item.page->meshlets[item.localMeshletIndex].triangleCount;
        }
        out.indices.reserve(static_cast<std::size_t>(totalTris) * 3u);
        out.triangleMaterialIds.reserve(static_cast<std::size_t>(totalTris));
        out.triangleFlags.reserve(static_cast<std::size_t>(totalTris));
        if (options.weldClusterSeams) {
            weldTable.reserve(static_cast<std::size_t>(totalTris / 2u) + 64u); // closed mesh: V ~ T/2
        }

        // Per-meshlet cache of welded ids: a local vertex is decoded and hashed once per meshlet
        // instead of once per triangle corner. Same local vertex => same position => same weld key,
        // and ids are still assigned at first use, so the output is identical to per-corner welding.
        constexpr u32 kNoId = 0xFFFFFFFFu;
        u32 localIds[256];
        for (const auto& item : items) {
            const auto& page = *item.page;
            const auto& m = page.meshlets[item.localMeshletIndex];
            const SurfaceFlags sf = static_cast<SurfaceFlags>(m.flags);
            if (hasFlag(sf, SurfaceFlags::RenderOnly) ||
                !hasFlag(sf, SurfaceFlags::BlocksCollision)) {
                continue;
            }
            const u16 matId = static_cast<u16>(m.materialIndex);
            if (!options.weldClusterSeams) {
                for (u32 t = 0; t < m.triangleCount; ++t) {
                    const u8 l0 = page.meshletTriangles[m.triangleOffset + t * 3u + 0u];
                    const u8 l1 = page.meshletTriangles[m.triangleOffset + t * 3u + 1u];
                    const u8 l2 = page.meshletTriangles[m.triangleOffset + t * 3u + 2u];
                    const u32 v0 = page.meshletVertices[m.vertexOffset + l0];
                    const u32 v1 = page.meshletVertices[m.vertexOffset + l1];
                    const u32 v2 = page.meshletVertices[m.vertexOffset + l2];
                    emitTriangle(asset.decodePosition(page, v0), asset.decodePosition(page, v1),
                                 asset.decodePosition(page, v2), matId, sf);
                }
                continue;
            }
            std::fill(std::begin(localIds), std::end(localIds), kNoId);
            const auto weldLocal = [&](u8 l) -> u32 {
                u32& id = localIds[l];
                if (id == kNoId) {
                    id = emitVertex(asset.decodePosition(page, page.meshletVertices[m.vertexOffset + l]));
                }
                return id;
            };
            for (u32 t = 0; t < m.triangleCount; ++t) {
                const u8* tri = &page.meshletTriangles[m.triangleOffset + t * 3u];
                const u32 i0 = weldLocal(tri[0]);
                const u32 i1 = weldLocal(tri[1]);
                const u32 i2 = weldLocal(tri[2]);
                if (i0 == i1 || i1 == i2 || i2 == i0) {
                    continue;
                }
                out.indices.push_back(i0);
                out.indices.push_back(i1);
                out.indices.push_back(i2);
                out.triangleMaterialIds.push_back(matId);
                out.triangleFlags.push_back(sf);
            }
        }
    }

    if (options.computeWorldPositions) {
        const sk::DMat4 worldTransform = options.worldTransform;
        out.worldPositions.resize(out.positions.size());
        for (std::size_t i = 0; i < out.positions.size(); ++i) {
            const sk::DVec3 world = sk::transformPoint(worldTransform, sk::DVec3(out.positions[i]));
            out.worldPositions[i] = {world.x, world.y, world.z};
        }
    }

    buildSubmeshRanges(out.triangleMaterialIds, out.triangleFlags, out.submeshRanges);
    return out;
}

Result<ExtractedVisibilityGeometry> extractVisibilityGeometry(
    const CyprismeAsset& asset, const VisibilityExtractOptions& options) {
    ExtractedVisibilityGeometry out{};
    out.localAabb = cyskalyr::Aabb{};

    const bool useProxy = (options.sourceMode == VisibilitySourceMode::VisibilityProxy &&
                           !asset.visibilityProxy.empty());

    if (options.sourceMode == VisibilitySourceMode::VisibilityProxy &&
        asset.visibilityProxy.empty() && !options.fallbackToBaseIfProxyMissing) {
        return Result<ExtractedVisibilityGeometry>::error(
            StatusCode::NotFound, "Asset does not contain a VisibilityProxy");
    }

    const double invEps = (options.weldEpsilon > 0.0f) ? (1.0 / static_cast<double>(options.weldEpsilon))
                                                       : kFallbackWeldInverse;
    WeldTable weldTable;

    auto emitVertex = [&](const cyskalyr::Vec3& p) -> u32 {
        if (!options.weldClusterSeams) {
            const u32 id = static_cast<u32>(out.positions.size());
            out.positions.push_back(p);
            out.localAabb.expand(p);
            return id;
        }
        const WeldKey key = makeWeldKey(p, invEps);
        bool inserted = false;
        const u32 id =
            weldTable.findOrInsert(key, static_cast<u32>(out.positions.size()), inserted);
        if (inserted) {
            out.positions.push_back(p);
            out.localAabb.expand(p);
        }
        return id;
    };

    auto emitVisTriangle = [&](const cyskalyr::Vec3& p0, const cyskalyr::Vec3& p1, const cyskalyr::Vec3& p2, const cyskalyr::Vec2& uv0,
                               const cyskalyr::Vec2& uv1, const cyskalyr::Vec2& uv2, bool hasUv, u16 matId,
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
            const sk::Vec3 a = p0;
            out.faceNormals.push_back(sk::normalizeOr(sk::cross(p1 - a, p2 - a),
                                                             cyskalyr::Vec3::up(), kMinDirectionLength));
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
                            proxyHasUv ? proxy.uv0[a] : cyskalyr::Vec2{},
                            proxyHasUv ? proxy.uv0[b] : cyskalyr::Vec2{},
                            proxyHasUv ? proxy.uv0[c] : cyskalyr::Vec2{}, proxyHasUv, matId, sf);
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
                                canReadUv ? asset.decodeUv0(page, v0) : cyskalyr::Vec2{},
                                canReadUv ? asset.decodeUv0(page, v1) : cyskalyr::Vec2{},
                                canReadUv ? asset.decodeUv0(page, v2) : cyskalyr::Vec2{}, canReadUv,
                                static_cast<u16>(m.materialIndex), sf);
            }
        }
    }

    buildSubmeshRanges(out.triangleMaterialIds, out.triangleFlags, out.submeshRanges);
    return out;
}

} // namespace cyprisme
