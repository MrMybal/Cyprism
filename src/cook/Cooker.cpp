#include "detail/Trace.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/DagBuilder.h"
#include "cyprisme/cook/ParallelFor.h"
#include "cyprisme/cook/ProxyBuilder.h"
#include "cyprisme/cook/RtPreparer.h"
#include "cyprisme/cook/SkeletalCooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/core/Hash.h"

#include <exception>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

namespace cyprisme {
namespace {

struct ProxyResults {
    std::optional<Result<ProxyMeshData>> collision;
    std::optional<Result<ProxyMeshData>> visibility;
};

[[nodiscard]] ProxyResults buildProxies(const CleanedMesh& cleaned, const CookSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.Proxies");
    ProxyResults out{};
    if (settings.buildCollisionProxy) {
        ProxyBuildSettings pCfg{};
        pCfg.targetTriangleRatio = settings.collisionProxyTargetRatio;
        pCfg.targetError = settings.collisionProxyTargetError;
        pCfg.preserveAlphaTestUvs = false;
        out.collision.emplace(buildCollisionProxy(cleaned, pCfg));
    }
    if (settings.buildVisibilityProxy) {
        ProxyBuildSettings pCfg{};
        pCfg.targetTriangleRatio = settings.visibilityProxyTargetRatio;
        pCfg.targetError = settings.visibilityProxyTargetError;
        pCfg.preserveAlphaTestUvs = true;
        out.visibility.emplace(buildVisibilityProxy(cleaned, pCfg));
    }
    return out;
}

/// Meshlets, cluster DAG (or one page), skeletal data and RT metadata: all but the proxies.
[[nodiscard]] Status cookGeometry(const CleanedMesh& cleaned, const CookSettings& settings,
                                  ICookJobs* jobs, u32 workers, CyprismeAsset& asset) {
    MeshletBuildSettings meshletCfg = settings.meshlet;
    meshletCfg.workerThreadCount = workers;
    meshletCfg.jobs = jobs;
    auto builtRes = buildMeshlets(cleaned, meshletCfg);
    if (!builtRes) {
        return builtRes.status();
    }
    BuiltMeshletSet built = builtRes.takeValue();

    asset.localAabb = cleaned.localAabb;
    asset.boundingSphere = cleaned.boundingSphere;
    asset.quantization =
        QuantizationConfig::fromAabb(cleaned.localAabb, settings.positionQuantization);
    asset.quantization.uvUseFloat16 = settings.uvUseFloat16 ? 1u : 0u;
    asset.maxMeshletVertices = settings.meshlet.maxVertices;
    asset.maxMeshletTriangles = settings.meshlet.maxTriangles;
    asset.maxLodLevel = 0u;
    asset.materials = cleaned.mesh.materials;
    asset.submeshes = std::move(built.submeshes);

    MeshFlags flags = MeshFlags::None;
    if (!cleaned.mesh.normals.empty()) flags |= MeshFlags::HasNormals;
    if (!cleaned.mesh.tangents.empty()) flags |= MeshFlags::HasTangents;
    if (!cleaned.mesh.uv0.empty()) flags |= MeshFlags::HasUv0;
    if (!cleaned.mesh.uv1.empty()) flags |= MeshFlags::HasUv1;
    if (!cleaned.mesh.colors.empty()) flags |= MeshFlags::HasColors;
    if (!cleaned.mesh.skinBoneIndices.empty()) flags |= MeshFlags::HasSkinning;
    if (!cleaned.mesh.morphTargets.empty()) flags |= MeshFlags::HasMorphTargets;
    if (settings.dynamicPositions) flags |= MeshFlags::DynamicPositions;

    std::vector<std::vector<u32>> pageVertexMaps; // per page local -> source vertex (morphs only)
    if (settings.buildClusterDag) {
        DagBuildSettings dagCfg{};
        dagCfg.meshlet = settings.meshlet;
        dagCfg.targetPageSizeBytes = settings.targetPageSizeBytes;
        dagCfg.workerThreadCount = workers;
        dagCfg.jobs = jobs;
        dagCfg.keepPageVertexMaps = !cleaned.mesh.morphTargets.empty();
        auto dagRes =
            buildClusterDag(cleaned, std::move(built), asset.quantization, flags, dagCfg);
        if (!dagRes) {
            return dagRes.status();
        }
        auto dag = dagRes.takeValue();
        asset.maxLodLevel = dag.maxLodLevel;
        asset.dagGroups = std::move(dag.groups);
        asset.dagNodes = std::move(dag.nodes);
        asset.dagTraversal = std::move(dag.traversal);
        pageVertexMaps = std::move(dag.pageVertexMaps);
        asset.pages = std::move(dag.pages);
        asset.pageTable = std::move(dag.pageTable);
        flags |= MeshFlags::HasClusterDag;
    } else {
        std::vector<u32> allClusterIndices(built.clusters.size());
        std::iota(allClusterIndices.begin(), allClusterIndices.end(), 0u);

        auto pageRes = packClustersIntoPage(
            cleaned.mesh, built.clusters, allClusterIndices, asset.quantization, flags, 0u,
            static_cast<u32>(StreamingPageFlags::RootPage),
            cleaned.mesh.morphTargets.empty() ? nullptr : &pageVertexMaps.emplace_back());
        if (!pageRes) {
            return pageRes.status();
        }
        built.clusters = {};
        asset.pages.push_back(pageRes.takeValue());

        StreamingPageDesc desc{};
        desc.pageIndex = 0u;
        desc.flags = static_cast<u32>(StreamingPageFlags::RootPage);
        desc.lodMin = asset.pages[0].lodMin;
        desc.lodMax = asset.pages[0].lodMax;
        desc.meshletCount = static_cast<u32>(asset.pages[0].meshlets.size());
        desc.vertexCount = asset.pages[0].vertexCount;
        desc.meshletVertexRefCount = static_cast<u32>(asset.pages[0].meshletVertices.size());
        desc.meshletTriangleByteCount = static_cast<u32>(asset.pages[0].meshletTriangles.size());
        asset.pageTable.push_back(desc);
    }

    asset.meshFlags = flags;

    if (!cleaned.mesh.skeleton.empty() || !cleaned.mesh.skinBoneIndices.empty() ||
        !cleaned.mesh.morphTargets.empty()) {
        const Status skelSt = cookSkeletalAndMorphs(cleaned, asset, {}, pageVertexMaps);
        if (!skelSt) {
            return skelSt;
        }
    }

    if (settings.buildRtMetadata) {
        const Status rtSt = prepareRtMetadata(asset);
        if (!rtSt) {
            return rtSt;
        }
    }
    return Status::ok();
}

} // namespace

Result<CookedResult> cookMesh(const RawMesh& input, const CookSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.Mesh");
    CYI_VALUE_SET(trace::inputTriangles, input.indices.size() / 3u);
    const cookdetail::JobsScope cookPool(settings.jobs, settings.workerThreadCount);
    const u32 workers = cookPool.workers();

    // Triangle reordering for the post-transform vertex cache is pointless here: meshlet building
    // reorders triangles and page packing reindexes vertices per page.
    CleanSettings cleanCfg = settings.clean;
    cleanCfg.optimizeTriangleOrder = false;
    cleanCfg.workerThreadCount = workers;
    cleanCfg.jobs = cookPool.jobs();
    auto cleanedRes = cleanMesh(input, cleanCfg);
    if (!cleanedRes) {
        CYI_LOG(Warning, "Cyprisme.Cook", cleanedRes.status().message.c_str());
        return cleanedRes.status();
    }
    CleanedMesh cleaned = cleanedRes.takeValue();

    // Proxies only depend on the cleaned mesh. With jobs, they are built next to the meshlets and
    // the DAG: two slots, whose own loops run on the same jobs. Without, after them.
    const bool wantProxies = settings.buildCollisionProxy || settings.buildVisibilityProxy;
    CyprismeAsset asset{};
    Status geometry = Status::ok();
    ProxyResults proxies{};
    ICookJobs* const jobs = cookPool.jobs();
    if (wantProxies && jobs != nullptr && workers > 1u) {
        std::exception_ptr errors[2];
        jobs->run(2u, [&](u32 slot) {
            try {
                if (slot == 0u) {
                    geometry = cookGeometry(cleaned, settings, jobs, workers, asset);
                } else {
                    proxies = buildProxies(cleaned, settings);
                }
            } catch (...) {
                errors[slot] = std::current_exception();
            }
        });
        for (const std::exception_ptr& error : errors) {
            if (error) {
                std::rethrow_exception(error);
            }
        }
    } else {
        geometry = cookGeometry(cleaned, settings, jobs, workers, asset);
        if (geometry && wantProxies) {
            proxies = buildProxies(cleaned, settings);
        }
    }
    if (!geometry) {
        return geometry;
    }

    if (proxies.collision) {
        if (!*proxies.collision) {
            return proxies.collision->status();
        }
        asset.collisionProxy = proxies.collision->takeValue();
        if (!asset.collisionProxy.empty()) {
            asset.meshFlags |= MeshFlags::HasCollisionProxy;
        }
    }
    if (proxies.visibility) {
        if (!*proxies.visibility) {
            return proxies.visibility->status();
        }
        asset.visibilityProxy = proxies.visibility->takeValue();
        if (!asset.visibilityProxy.empty()) {
            asset.meshFlags |= MeshFlags::HasVisibilityProxy;
        }
    }

    // Nothing reads the cleaned mesh any more: move instead of copying user payloads.
    asset.userChunks = std::move(cleaned.mesh.userChunks);

    CookedResult result{};
    result.asset = std::move(asset);
    result.cleanStats = cleaned.stats;
    CYI_VALUE_SET(trace::outputMeshlets, result.asset.totalResidentMeshlets());
    CYI_VALUE_SET(trace::outputPages, result.asset.pages.size());
    return result;
}

} // namespace cyprisme
