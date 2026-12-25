#include "detail/Trace.h"
#include "cyprisme/cook/ProxyBuilder.h"
#include <cyskalyr/CySkalyr.h>
#include "detail/MeshoptApi.h"

#include <algorithm>
#include <vector>

namespace cyprisme {
namespace {

[[nodiscard]] Result<ProxyMeshData> buildFilteredProxy(const CleanedMesh& cleaned,
                                                       SurfaceFlags requiredFlag,
                                                       bool excludeRenderOnly, bool keepAlphaUvs,
                                                       const ProxyBuildSettings& settings) {
    const auto& mesh = cleaned.mesh;
    if (mesh.positions.empty() || mesh.indices.empty()) {
        return Result<ProxyMeshData>::error(StatusCode::EmptyInput, "CleanedMesh is empty");
    }

    ProxyMeshData proxy{};
    proxy.localAabb = cyskalyr::Aabb{};

    const bool hasUv0 = !mesh.uv0.empty();
    const bool emitUv = keepAlphaUvs && hasUv0;
    bool anyAlphaTested = false;

    // Every per-submesh step below works in a part-local vertex space so its cost (and the
    // meshoptimizer temporaries) scales with the submesh, never with the whole mesh vertex count.
    // `partLocal` maps a mesh vertex to its part-local slot; only the touched entries are restored
    // to kInvalidId after each submesh, so the table is allocated and cleared once per build.
    std::vector<u32> partLocal(mesh.positions.size(), kInvalidId);
    std::vector<u32> partTouched;     // part-local slot -> mesh vertex, in first-occurrence order
    std::vector<u32> partIdx;         // submesh indices in part-local space
    std::vector<cyskalyr::Vec3> partPos;        // gathered positions of the touched vertices
    std::vector<cyskalyr::Vec2> partUv;         // gathered uv0 of the touched vertices (multi-stream weld)
    std::vector<unsigned int> weld;   // part-local slot -> welded vertex
    std::vector<u32> uvWinner;        // welded vertex -> mesh vertex that supplies its uv0

    std::vector<cyskalyr::Vec3> localPos;
    std::vector<cyskalyr::Vec2> localUv;
    std::vector<u32> localIdx;
    std::vector<u32> simpIdx;
    std::vector<unsigned int> fetchRemap;
    std::vector<cyskalyr::Vec3> compactPos;
    std::vector<cyskalyr::Vec2> compactUv;
    std::vector<u32> compactIdx;

    // Process per submesh so material IDs, SurfaceFlags, and AlphaTested UVs are strictly preserved
    for (const auto& sm : mesh.submeshes) {
        const u32 matIdx = sm.materialIndex < mesh.materials.size() ? sm.materialIndex : 0u;
        const SurfaceFlags sf = mesh.materials[matIdx].flags;
        if (excludeRenderOnly && hasFlag(sf, SurfaceFlags::RenderOnly)) {
            continue;
        }
        if (!hasFlag(sf, requiredFlag)) {
            continue;
        }
        if (sm.indexCount < 3u) {
            continue;
        }

        const bool isAlphaTested = hasFlag(sf, SurfaceFlags::AlphaTested);
        if (isAlphaTested) {
            anyAlphaTested = true;
        }
        const bool weldWithUv = keepAlphaUvs && isAlphaTested && hasUv0;

        // Compact the submesh vertices into part-local space (first-occurrence order).
        const u32* const subIdx = mesh.indices.data() + sm.firstIndex;
        const std::size_t subCount = sm.indexCount;
        partTouched.clear();
        partIdx.resize(subCount);
        for (std::size_t i = 0; i < subCount; ++i) {
            const u32 v = subIdx[i];
            u32 local = partLocal[v];
            if (local == kInvalidId) {
                local = static_cast<u32>(partTouched.size());
                partLocal[v] = local;
                partTouched.push_back(v);
            }
            partIdx[i] = local;
        }
        for (u32 v : partTouched) {
            partLocal[v] = kInvalidId;
        }
        const std::size_t partV = partTouched.size();
        partPos.resize(partV);
        for (std::size_t c = 0; c < partV; ++c) {
            partPos[c] = mesh.positions[partTouched[c]];
        }

        // Weld positions (or pos+uv if AlphaTested visibility proxy). Part-local slots first appear
        // in ascending order within partIdx, so the unindexed remap visits them in the same order an
        // indexed remap over partIdx would and yields the identical welded numbering.
        weld.resize(partV);
        std::size_t uniqueV = 0;
        if (weldWithUv) {
            partUv.resize(partV);
            for (std::size_t c = 0; c < partV; ++c) {
                partUv[c] = mesh.uv0[partTouched[c]];
            }
            const meshopt_Stream streams[2] = {
                {partPos.data(), sizeof(cyskalyr::Vec3), sizeof(cyskalyr::Vec3)},
                {partUv.data(), sizeof(cyskalyr::Vec2), sizeof(cyskalyr::Vec2)},
            };
            uniqueV = meshopt_generateVertexRemapMulti(weld.data(), nullptr, partV, partV, streams,
                                                       2u);
        } else {
            // Position-only welding for clean, watertight collision/opaque proxy simplification
            uniqueV = meshopt_generateVertexRemap(weld.data(), nullptr, partV, partPos.data(), partV,
                                                  sizeof(cyskalyr::Vec3));
        }

        // Welded vertices share bit-identical positions (and uvs on the multi-stream path), so any
        // member of a weld class can supply them.
        localPos.resize(uniqueV);
        for (std::size_t c = 0; c < partV; ++c) {
            localPos[weld[c]] = partPos[c];
        }
        localUv.clear();
        if (weldWithUv) {
            localUv.resize(uniqueV);
            for (std::size_t c = 0; c < partV; ++c) {
                localUv[weld[c]] = partUv[c];
            }
        } else if (emitUv) {
            // Position-only weld keeps the uv0 of the highest mesh vertex index in each weld class
            // (the last write of a whole-mesh remapVertexBuffer pass).
            uvWinner.assign(uniqueV, kInvalidId);
            const std::size_t uvCount = mesh.uv0.size();
            for (std::size_t c = 0; c < partV; ++c) {
                const u32 v = partTouched[c];
                if (v >= uvCount) {
                    continue;
                }
                u32& w = uvWinner[weld[c]];
                if (w == kInvalidId || v > w) {
                    w = v;
                }
            }
            localUv.resize(uniqueV, {0.0f, 0.0f});
            for (std::size_t u = 0; u < uniqueV; ++u) {
                if (uvWinner[u] != kInvalidId) {
                    localUv[u] = mesh.uv0[uvWinner[u]];
                }
            }
        }
        localIdx.resize(subCount);
        for (std::size_t i = 0; i < subCount; ++i) {
            localIdx[i] = weld[partIdx[i]];
        }

        // Simplify toward targetTriangleRatio & targetError
        const std::size_t inTris = localIdx.size() / 3u;
        // Down to one triangle in a hundred thousand: a scan of millions of triangles needs it.
        // targetError still bounds what the shape loses.
        const float ratio = cyskalyr::clamp(settings.targetTriangleRatio, 1.0e-5f, 1.0f);
        const std::size_t targetTris = std::max<std::size_t>(
            1u, static_cast<std::size_t>(cyskalyr::floor(static_cast<float>(inTris) * ratio)));
        std::size_t simpCount = localIdx.size();

        if (targetTris < inTris) {
            simpIdx.resize(localIdx.size());
            if (keepAlphaUvs && isAlphaTested && !localUv.empty()) {
                const float uvWeights[2] = {0.5f, 0.5f};
                simpCount = meshopt_simplifyWithAttributes(
                    simpIdx.data(), localIdx.data(), localIdx.size(), &localPos[0].x,
                    localPos.size(), sizeof(cyskalyr::Vec3), &localUv[0].x, sizeof(cyskalyr::Vec2), uvWeights, 2,
                    nullptr, targetTris * 3u, settings.targetError, meshopt_SimplifyLockBorder,
                    nullptr);
            } else {
                simpCount = meshopt_simplify(
                    simpIdx.data(), localIdx.data(), localIdx.size(), &localPos[0].x,
                    localPos.size(), sizeof(cyskalyr::Vec3), targetTris * 3u, settings.targetError,
                    meshopt_SimplifyLockBorder, nullptr);
            }
            simpIdx.resize(simpCount);
            if (simpIdx.size() < 3u) {
                simpIdx = localIdx;
            }
        } else {
            simpIdx = localIdx;
        }

        // Compact unused vertices after simplification
        fetchRemap.resize(localPos.size());
        const std::size_t compactV = meshopt_optimizeVertexFetchRemap(
            fetchRemap.data(), simpIdx.data(), simpIdx.size(), localPos.size());
        compactPos.resize(compactV);
        meshopt_remapVertexBuffer(compactPos.data(), localPos.data(), localPos.size(), sizeof(cyskalyr::Vec3),
                                  fetchRemap.data());
        compactUv.clear();
        if (!localUv.empty()) {
            compactUv.resize(compactV);
            meshopt_remapVertexBuffer(compactUv.data(), localUv.data(), localUv.size(), sizeof(cyskalyr::Vec2),
                                      fetchRemap.data());
        }
        compactIdx.resize(simpIdx.size());
        meshopt_remapIndexBuffer(compactIdx.data(), simpIdx.data(), simpIdx.size(),
                                 fetchRemap.data());

        // Append to proxy
        const u32 baseVert = static_cast<u32>(proxy.positions.size());
        proxy.positions.insert(proxy.positions.end(), compactPos.begin(), compactPos.end());
        for (const auto& p : compactPos) {
            proxy.localAabb.expand(p);
        }
        if (emitUv) {
            if (!compactUv.empty()) {
                proxy.uv0.insert(proxy.uv0.end(), compactUv.begin(), compactUv.end());
            } else {
                proxy.uv0.resize(proxy.positions.size(), {0.0f, 0.0f});
            }
        }
        const std::size_t idxBase = proxy.indices.size();
        proxy.indices.resize(idxBase + compactIdx.size());
        for (std::size_t i = 0; i < compactIdx.size(); ++i) {
            proxy.indices[idxBase + i] = baseVert + compactIdx[i];
        }
        const std::size_t outTris = compactIdx.size() / 3u;
        proxy.triangleMaterialIds.insert(proxy.triangleMaterialIds.end(), outTris,
                                         static_cast<u16>(matIdx));
        proxy.triangleFlags.insert(proxy.triangleFlags.end(), outTris, sf);
    }

    if (!anyAlphaTested) {
        proxy.uv0.clear();
    }

    return proxy;
}

} // namespace

Result<ProxyMeshData> buildCollisionProxy(const CleanedMesh& cleaned,
                                          const ProxyBuildSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.CollisionProxy");
    return buildFilteredProxy(cleaned, SurfaceFlags::BlocksCollision, /*excludeRenderOnly=*/true,
                              /*keepAlphaUvs=*/false, settings);
}

Result<ProxyMeshData> buildVisibilityProxy(const CleanedMesh& cleaned,
                                           const ProxyBuildSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.VisibilityProxy");
    return buildFilteredProxy(cleaned, SurfaceFlags::BlocksVisibility, /*excludeRenderOnly=*/false,
                              settings.preserveAlphaTestUvs, settings);
}

} // namespace cyprisme
