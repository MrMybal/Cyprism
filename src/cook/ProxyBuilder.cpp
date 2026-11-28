#include "cyprisme/cook/ProxyBuilder.h"
#include "meshoptimizer.h"

#include <algorithm>
#include <cmath>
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
    proxy.localAabb = Aabb3f::empty();

    const bool hasUv0 = !mesh.uv0.empty();
    bool anyAlphaTested = false;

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

        // Gather submesh triangles & weld positions (or pos+uv if AlphaTested visibility proxy)
        std::vector<u32> subIdx(mesh.indices.begin() + sm.firstIndex,
                                mesh.indices.begin() + sm.firstIndex + sm.indexCount);

        std::vector<Vec3> localPos;
        std::vector<Vec2> localUv;
        std::vector<u32> localIdx;

        if (keepAlphaUvs && isAlphaTested && hasUv0) {
            std::vector<meshopt_Stream> streams = {
                {mesh.positions.data(), sizeof(Vec3), sizeof(Vec3)},
                {mesh.uv0.data(), sizeof(Vec2), sizeof(Vec2)},
            };
            std::vector<unsigned int> remap(mesh.positions.size());
            const std::size_t uniqueV = meshopt_generateVertexRemapMulti(
                remap.data(), subIdx.data(), subIdx.size(), mesh.positions.size(), streams.data(),
                streams.size());
            localPos.resize(uniqueV);
            localUv.resize(uniqueV);
            meshopt_remapVertexBuffer(localPos.data(), mesh.positions.data(), mesh.positions.size(),
                                      sizeof(Vec3), remap.data());
            meshopt_remapVertexBuffer(localUv.data(), mesh.uv0.data(), mesh.uv0.size(), sizeof(Vec2),
                                      remap.data());
            localIdx.resize(subIdx.size());
            meshopt_remapIndexBuffer(localIdx.data(), subIdx.data(), subIdx.size(), remap.data());
        } else {
            // Position-only welding for clean, watertight collision/opaque proxy simplification
            std::vector<unsigned int> remap(mesh.positions.size());
            const std::size_t uniqueV = meshopt_generateVertexRemap(
                remap.data(), subIdx.data(), subIdx.size(), mesh.positions.data(),
                mesh.positions.size(), sizeof(Vec3));
            localPos.resize(uniqueV);
            meshopt_remapVertexBuffer(localPos.data(), mesh.positions.data(), mesh.positions.size(),
                                      sizeof(Vec3), remap.data());
            if (keepAlphaUvs && hasUv0) {
                localUv.resize(uniqueV, {0.0f, 0.0f});
                meshopt_remapVertexBuffer(localUv.data(), mesh.uv0.data(), mesh.uv0.size(),
                                          sizeof(Vec2), remap.data());
            }
            localIdx.resize(subIdx.size());
            meshopt_remapIndexBuffer(localIdx.data(), subIdx.data(), subIdx.size(), remap.data());
        }

        // Simplify toward targetTriangleRatio & targetError
        const std::size_t inTris = localIdx.size() / 3u;
        const float ratio = std::clamp(settings.targetTriangleRatio, 0.05f, 1.0f);
        const std::size_t targetTris = std::max<std::size_t>(
            1u, static_cast<std::size_t>(std::floor(static_cast<float>(inTris) * ratio)));
        std::vector<u32> simpIdx(localIdx.size());
        std::size_t simpCount = localIdx.size();

        if (targetTris < inTris) {
            if (keepAlphaUvs && isAlphaTested && !localUv.empty()) {
                const float uvWeights[2] = {0.5f, 0.5f};
                simpCount = meshopt_simplifyWithAttributes(
                    simpIdx.data(), localIdx.data(), localIdx.size(), &localPos[0].x,
                    localPos.size(), sizeof(Vec3), &localUv[0].x, sizeof(Vec2), uvWeights, 2,
                    nullptr, targetTris * 3u, settings.targetError, meshopt_SimplifyLockBorder,
                    nullptr);
            } else {
                simpCount = meshopt_simplify(
                    simpIdx.data(), localIdx.data(), localIdx.size(), &localPos[0].x,
                    localPos.size(), sizeof(Vec3), targetTris * 3u, settings.targetError,
                    meshopt_SimplifyLockBorder, nullptr);
            }
        } else {
            simpIdx = localIdx;
        }
        simpIdx.resize(simpCount);
        if (simpIdx.size() < 3u) {
            simpIdx = localIdx;
        }

        // Compact unused vertices after simplification
        std::vector<unsigned int> fetchRemap(localPos.size());
        const std::size_t compactV = meshopt_optimizeVertexFetchRemap(
            fetchRemap.data(), simpIdx.data(), simpIdx.size(), localPos.size());
        std::vector<Vec3> compactPos(compactV);
        meshopt_remapVertexBuffer(compactPos.data(), localPos.data(), localPos.size(), sizeof(Vec3),
                                  fetchRemap.data());
        std::vector<Vec2> compactUv;
        if (!localUv.empty()) {
            compactUv.resize(compactV);
            meshopt_remapVertexBuffer(compactUv.data(), localUv.data(), localUv.size(), sizeof(Vec2),
                                      fetchRemap.data());
        }
        std::vector<u32> compactIdx(simpIdx.size());
        meshopt_remapIndexBuffer(compactIdx.data(), simpIdx.data(), simpIdx.size(),
                                 fetchRemap.data());

        // Append to proxy
        const u32 baseVert = static_cast<u32>(proxy.positions.size());
        for (const auto& p : compactPos) {
            proxy.positions.push_back(p);
            proxy.localAabb.expand(p);
        }
        if (keepAlphaUvs && hasUv0) {
            if (!compactUv.empty()) {
                proxy.uv0.insert(proxy.uv0.end(), compactUv.begin(), compactUv.end());
            } else {
                proxy.uv0.resize(proxy.positions.size(), {0.0f, 0.0f});
            }
        }
        for (u32 idx : compactIdx) {
            proxy.indices.push_back(baseVert + idx);
        }
        const std::size_t outTris = compactIdx.size() / 3u;
        for (std::size_t t = 0; t < outTris; ++t) {
            proxy.triangleMaterialIds.push_back(static_cast<u16>(matIdx));
            proxy.triangleFlags.push_back(sf);
        }
    }

    if (!anyAlphaTested) {
        proxy.uv0.clear();
    }

    return proxy;
}

} // namespace

Result<ProxyMeshData> buildCollisionProxy(const CleanedMesh& cleaned,
                                          const ProxyBuildSettings& settings) {
    return buildFilteredProxy(cleaned, SurfaceFlags::BlocksCollision, /*excludeRenderOnly=*/true,
                              /*keepAlphaUvs=*/false, settings);
}

Result<ProxyMeshData> buildVisibilityProxy(const CleanedMesh& cleaned,
                                           const ProxyBuildSettings& settings) {
    return buildFilteredProxy(cleaned, SurfaceFlags::BlocksVisibility, /*excludeRenderOnly=*/false,
                              settings.preserveAlphaTestUvs, settings);
}

} // namespace cyprisme
