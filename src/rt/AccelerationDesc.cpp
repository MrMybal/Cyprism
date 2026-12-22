#include "detail/Trace.h"
#include "cyprisme/rt/AccelerationDesc.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>
#include <map>
#include <utility>

namespace cyprisme {

Result<BlasBuildDesc> buildBlasBuildDesc(const CyprismeAsset& asset, u32 targetLodLevel) {
    CYI_SCOPE("Cyprisme.Runtime.BlasDesc");
    return buildBlasBuildDesc(asset, targetLodLevel, BlasBuildOptions{});
}

Result<BlasBuildDesc> buildBlasBuildDesc(const CyprismeAsset& asset, u32 targetLodLevel,
                                         const BlasBuildOptions& options) {
    CYI_SCOPE("Cyprisme.Runtime.BlasDesc");
    if (asset.pages.empty()) {
        return Result<BlasBuildDesc>::error(StatusCode::EmptyInput,
                                            "Asset has no resident pages for BLAS build");
    }

    const u32 clampedLod = std::min(targetLodLevel, asset.maxLodLevel);

    struct MeshletRef {
        const MeshletPageData* page = nullptr;
        u32 localMeshletIndex = 0;
        u32 materialIndex = 0;
        SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    };

    std::vector<MeshletRef> refs;
    if (!asset.dagNodes.empty()) {
        for (const auto& node : asset.dagNodes) {
            if (!isNodeAtLod(node, clampedLod)) {
                continue;
            }
            const auto* page = asset.findResidentPage(node.pageIndex);
            if (!page || node.childOffset >= page->meshlets.size()) {
                continue;
            }
            const auto& m = page->meshlets[node.childOffset];
            refs.push_back(
                {page, node.childOffset, m.materialIndex, static_cast<SurfaceFlags>(m.flags)});
        }
    } else {
        for (const auto& page : asset.pages) {
            for (u32 mi = 0; mi < static_cast<u32>(page.meshlets.size()); ++mi) {
                const auto& m = page.meshlets[mi];
                refs.push_back({&page, mi, m.materialIndex, static_cast<SurfaceFlags>(m.flags)});
            }
        }
    }

    if (refs.empty()) {
        return Result<BlasBuildDesc>::error(StatusCode::NotFound,
                                            "No resident meshlets found for requested BLAS LOD");
    }

    // Group deterministically by (materialIndex, surfaceFlags) so each BLAS geometry slice has uniform RT flags
    std::stable_sort(refs.begin(), refs.end(), [](const MeshletRef& a, const MeshletRef& b) {
        if (a.materialIndex != b.materialIndex) {
            return a.materialIndex < b.materialIndex;
        }
        return static_cast<u32>(a.surfaceFlags) < static_cast<u32>(b.surfaceFlags);
    });

    BlasBuildDesc desc{};
    desc.sourceLodLevel = clampedLod;
    desc.allowUpdate = asset.rtMetadata.allowDynamicUpdate != 0u ||
                       hasFlag(asset.meshFlags, MeshFlags::DynamicPositions) ||
                       hasFlag(asset.meshFlags, MeshFlags::HasSkinning);
    desc.preferFastTrace = !desc.allowUpdate;
    desc.localAabb = cyskalyr::Aabb{};

    std::size_t idx = 0;
    while (idx < refs.size()) {
        const u32 matIdx = refs[idx].materialIndex;
        const SurfaceFlags sf = refs[idx].surfaceFlags;

        BlasGeometrySlice slice{};
        slice.materialIndex = matIdx;
        slice.surfaceFlags = sf;
        slice.firstIndex = static_cast<u32>(desc.indices.size());
        slice.localAabb = cyskalyr::Aabb{};

        while (idx < refs.size() && refs[idx].materialIndex == matIdx &&
               refs[idx].surfaceFlags == sf) {
            const MeshletPageData& page = *refs[idx].page;
            const auto& m = page.meshlets[refs[idx].localMeshletIndex];
            const u32 baseVertex = static_cast<u32>(desc.positions.size());

            for (u32 v = 0; v < m.vertexCount; ++v) {
                const u32 pv = page.meshletVertices[m.vertexOffset + v];
                const cyskalyr::Vec3 pos = asset.decodePosition(page, pv);
                desc.positions.push_back(pos);
                if (options.includeUv0) {
                    desc.uv0.push_back(asset.decodeUv0(page, pv));
                }
                slice.localAabb.expand(pos);
                desc.localAabb.expand(pos);
            }
            for (u32 t = 0; t < m.triangleCount * 3u; ++t) {
                const u8 lv = page.meshletTriangles[m.triangleOffset + t];
                desc.indices.push_back(baseVertex + static_cast<u32>(lv));
            }
            ++idx;
        }

        slice.indexCount = static_cast<u32>(desc.indices.size()) - slice.firstIndex;
        if (slice.indexCount > 0u) {
            desc.geometries.push_back(slice);
        }
    }

    return desc;
}

std::vector<ClusterGroupBlasDesc> buildClusterGroupBlasDescs(const CyprismeAsset& asset) {
    CYI_SCOPE("Cyprisme.Runtime.ClusterGroupBlas");
    std::vector<ClusterGroupBlasDesc> out;

    if (!asset.rtMetadata.clusterGroups.empty()) {
        out.reserve(asset.rtMetadata.clusterGroups.size());
        for (const auto& cg : asset.rtMetadata.clusterGroups) {
            ClusterGroupBlasDesc desc{};
            desc.groupIndex = cg.groupIndex;
            desc.pageIndex = cg.pageIndex;
            desc.firstMeshlet = cg.firstMeshlet;
            desc.meshletCount = cg.meshletCount;
            desc.surfaceFlags = cg.surfaceFlags;
            desc.localAabb = cg.localAabb;
            desc.boundingSphere = (cg.localAabb.isEmpty() ? cyskalyr::Sphere{} : cyskalyr::Sphere::fromAabb(cg.localAabb));

            if (const auto* page = asset.findResidentPage(cg.pageIndex)) {
                for (u32 k = 0; k < cg.meshletCount; ++k) {
                    const u32 mi = cg.firstMeshlet + k;
                    if (mi < page->meshlets.size()) {
                        desc.totalVertices += page->meshlets[mi].vertexCount;
                        desc.totalTriangles += page->meshlets[mi].triangleCount;
                    }
                }
            }
            out.push_back(desc);
        }
        return out;
    }

    // Fallback: synthesize one group per resident page
    u32 groupCounter = 0;
    for (const auto& page : asset.pages) {
        if (page.meshlets.empty()) {
            continue;
        }
        ClusterGroupBlasDesc desc{};
        desc.groupIndex = groupCounter++;
        desc.pageIndex = page.pageIndex;
        desc.firstMeshlet = 0u;
        desc.meshletCount = static_cast<u32>(page.meshlets.size());
        desc.surfaceFlags = static_cast<SurfaceFlags>(page.meshlets[0].flags);
        for (const auto& m : page.meshlets) {
            desc.totalVertices += m.vertexCount;
            desc.totalTriangles += m.triangleCount;
            for (u32 v = 0; v < m.vertexCount; ++v) {
                desc.localAabb.expand(
                    asset.decodePosition(page, page.meshletVertices[m.vertexOffset + v]));
            }
        }
        desc.boundingSphere = (desc.localAabb.isEmpty() ? cyskalyr::Sphere{} : cyskalyr::Sphere::fromAabb(desc.localAabb));
        out.push_back(desc);
    }
    return out;
}

std::vector<ClusterAccelerationDesc> buildClusterAccelerationDescs(const CyprismeAsset& asset,
                                                                   u32 filterPageIndex) {
    CYI_SCOPE("Cyprisme.Runtime.ClusterAcceleration");
    std::vector<ClusterAccelerationDesc> out;
    u32 runningClusterId = 0;

    for (const auto& page : asset.pages) {
        if (filterPageIndex != kInvalidId && page.pageIndex != filterPageIndex) {
            runningClusterId += static_cast<u32>(page.meshlets.size());
            continue;
        }
        out.reserve(out.size() + page.meshlets.size());
        for (u32 mi = 0; mi < static_cast<u32>(page.meshlets.size()); ++mi) {
            const auto& m = page.meshlets[mi];
            ClusterAccelerationDesc cd{};
            cd.clusterId = runningClusterId++;
            cd.pageIndex = page.pageIndex;
            cd.localMeshletIndex = mi;
            cd.materialIndex = m.materialIndex;
            cd.vertexOffset = m.vertexOffset;
            cd.vertexCount = m.vertexCount;
            cd.triangleOffset = m.triangleOffset;
            cd.triangleCount = m.triangleCount;
            cd.surfaceFlags = static_cast<SurfaceFlags>(m.flags);
            cd.positionMode = asset.quantization.positionMode;
            cd.boundingSphere = {{m.boundingSphere.x, m.boundingSphere.y, m.boundingSphere.z},
                                 m.boundingSphere.w};
            cd.localAabb = cyskalyr::Aabb{};
            for (u32 v = 0; v < m.vertexCount; ++v) {
                cd.localAabb.expand(
                    asset.decodePosition(page, page.meshletVertices[m.vertexOffset + v]));
            }
            out.push_back(cd);
        }
    }
    return out;
}

DynamicBlasRefitDesc buildDynamicBlasRefitDesc(const CyprismeAsset& asset) noexcept {
    DynamicBlasRefitDesc desc{};
    desc.hasSkinning = hasFlag(asset.meshFlags, MeshFlags::HasSkinning);
    desc.hasMorphTargets = hasFlag(asset.meshFlags, MeshFlags::HasMorphTargets);
    desc.allowUpdate = asset.rtMetadata.allowDynamicUpdate != 0u || desc.hasSkinning ||
                       desc.hasMorphTargets ||
                       hasFlag(asset.meshFlags, MeshFlags::DynamicPositions);
    desc.conservativeBindAabb = asset.localAabb;
    if (asset.dagNodes.empty()) {
        for (const auto& page : asset.pages) {
            desc.totalDynamicVertices += page.vertexCount;
            desc.meshletCount += static_cast<u32>(page.meshlets.size());
            for (const auto& m : page.meshlets) {
                desc.totalDynamicTriangles += m.triangleCount;
            }
        }
        return desc;
    }
    // The clusters of LOD 0, page by page: a page can also hold coarser ones, which are not in the
    // BLAS. The vertices of a page are deformed together, so they all count.
    std::vector<const MeshletPageData*> pages;
    buildResidentPageLookup(asset, pages);
    std::vector<u8> counted(pages.size(), 0u);
    for (const auto& node : asset.dagNodes) {
        const MeshletPageData* page = node.pageIndex < pages.size() ? pages[node.pageIndex] : nullptr;
        if (!isNodeAtLod(node, 0u) || page == nullptr || node.childOffset >= page->meshlets.size()) {
            continue;
        }
        ++desc.meshletCount;
        desc.totalDynamicTriangles += page->meshlets[node.childOffset].triangleCount;
        if (counted[node.pageIndex] == 0u) {
            counted[node.pageIndex] = 1u;
            desc.totalDynamicVertices += page->vertexCount;
        }
    }
    return desc;
}

} // namespace cyprisme
