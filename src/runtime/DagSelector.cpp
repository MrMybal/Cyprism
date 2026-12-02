#include "detail/Trace.h"
#include "cyprisme/runtime/DagSelector.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>
#include <limits>

namespace cyprisme {
namespace sk = cyskalyr;

namespace {

[[nodiscard]] inline sk::Sphere sphereOf(const gpu::Float4& s) noexcept {
    return {{s.x, s.y, s.z}, s.w};
}

/// Every triangle of the meshlet faces away from the camera (the meshlet's normal cone).
[[nodiscard]] inline bool facesAway(const gpu::GpuMeshlet& m, const sk::Vec3& camera) noexcept {
    const sk::NormalCone cone{{m.normalCone.x, m.normalCone.y, m.normalCone.z}, m.normalCone.w};
    return sk::facesAway(cone, sphereOf(m.boundingSphere), camera);
}

} // namespace

float computeProjectedErrorPixels(const cyskalyr::Sphere& sphere, float geometricError,
                                  const DagViewParams& view) noexcept {
    if (geometricError <= 0.0f) {
        return 0.0f;
    }
    if (geometricError >= std::numeric_limits<float>::max() * 0.5f) {
        return std::numeric_limits<float>::max();
    }
    const float centerDist = sk::length(sphere.center - view.cameraLocalPos);
    const float surfDist = sk::max(centerDist - sphere.radius, view.nearDistance);
    return (geometricError / surfDist) * view.projectionScale;
}

void selectDagCut(const CyprismeAsset& asset, const DagViewParams& view,
                  DagSelectionScratch& scratch) noexcept {
    CYI_SCOPE("Cyprisme.Runtime.SelectDag");
    scratch.clear();
    const sk::Frustum frustum = view.frustum;
    const sk::Vec3 camera = view.cameraLocalPos;

    // Non-DAG fallback: select all resident LOD0 meshlets
    if (asset.dagNodes.empty()) {
        for (const auto& page : asset.pages) {
            if (view.residentPageMask && page.pageIndex < view.residentPageMaskSize &&
                view.residentPageMask[page.pageIndex] == 0u) {
                continue;
            }
            for (u32 mIdx = 0; mIdx < static_cast<u32>(page.meshlets.size()); ++mIdx) {
                const auto& m = page.meshlets[mIdx];
                if (view.enableFrustumCull && !sk::overlaps(frustum, sphereOf(m.boundingSphere))) {
                    continue;
                }
                if (view.enableConeCull && facesAway(m, camera)) {
                    continue;
                }
                scratch.selectedClusters.push_back({page.pageIndex, mIdx, kInvalidId, page.lodMin});
            }
        }
        return;
    }

    const bool useMask = (view.residentPageMask != nullptr && view.residentPageMaskSize > 0u);
    if (useMask) {
        // Sized every call (allocation-free once reserved) so page requests are never dropped.
        scratch.requestedPageSeen.assign(asset.pageTable.size(), 0u);
    }
    buildResidentPageLookup(asset, scratch.pageLookup);
    const auto* const* pageLut = scratch.pageLookup.data();
    const u32 pageLutSize = static_cast<u32>(scratch.pageLookup.size());

    const auto recordPageRequest = [&](u32 pageIdx) noexcept {
        if (!useMask) {
            return;
        }
        if (pageIdx < scratch.requestedPageSeen.size()) {
            if (scratch.requestedPageSeen[pageIdx] == 0u) {
                scratch.requestedPageSeen[pageIdx] = 1u;
                scratch.requestedPages.push_back(pageIdx);
            }
        }
    };

    const auto isResident = [&](u32 pageIdx) noexcept -> bool {
        if (!useMask) {
            return true;
        }
        return pageIdx < view.residentPageMaskSize && view.residentPageMask[pageIdx] != 0u;
    };

    const float tau = view.maxErrorPixels;
    const u32 nodeCount = static_cast<u32>(asset.dagNodes.size());
    const gpu::GpuDagNode* nodes = asset.dagNodes.data();

    // Residency + visibility for a node that passed the cut predicate.
    const auto emitCutNode = [&](u32 ni, const gpu::GpuDagNode& node) noexcept {
        if (!isResident(node.pageIndex)) {
            recordPageRequest(node.pageIndex);
            return;
        }
        // Optional visibility culling (only applied to resident selected clusters)
        const MeshletPageData* page = node.pageIndex < pageLutSize
                                          ? pageLut[node.pageIndex]
                                          : asset.findResidentPage(node.pageIndex);
        if (page && node.childOffset < page->meshlets.size()) {
            const auto& m = page->meshlets[node.childOffset];
            if (view.enableFrustumCull && !sk::overlaps(frustum, sphereOf(m.boundingSphere))) {
                return;
            }
            if (view.enableConeCull && facesAway(m, camera)) {
                return;
            }
        }
        scratch.selectedClusters.push_back({node.pageIndex, node.childOffset, ni, node.lodLevel});
    };

    // Exact crack-free Nanite cut predicate:
    // select a cluster iff its own error is acceptable (<= tau) AND its parent's error is too high
    // (> tau).
    const auto selfErrorAcceptable = [&](const gpu::GpuDagNode& node) noexcept {
        const cyskalyr::Sphere selfSphere{
            {node.boundingSphere.x, node.boundingSphere.y, node.boundingSphere.z},
            node.boundingSphere.w,
        };
        return computeProjectedErrorPixels(selfSphere, node.error, view) <= tau;
    };
    const auto parentErrorTooHigh = [&](const gpu::GpuDagNode& node) noexcept {
        const cyskalyr::Sphere parentSphere{
            {node.parentBoundingSphere.x, node.parentBoundingSphere.y, node.parentBoundingSphere.z},
            node.parentBoundingSphere.w,
        };
        return computeProjectedErrorPixels(parentSphere, node.parentError, view) > tau;
    };

    const DagTraversalData& trav = asset.dagTraversal;
    const u32 groupCount = static_cast<u32>(asset.dagGroups.size());
    const bool hierarchical = !view.forceFlatTraversal && !trav.empty() &&
                              trav.nodeCreatedByGroup.size() == nodeCount &&
                              trav.groupCullSpheres.size() == groupCount &&
                              trav.rootNodeStart <= nodeCount;

    if (!hierarchical) {
        for (u32 ni = 0; ni < nodeCount; ++ni) {
            const auto& node = nodes[ni];
            // Evaluated lazily: most nodes fail the first test, so the parent sphere is rarely
            // touched.
            if (!selfErrorAcceptable(node) || !parentErrorTooHigh(node)) {
                continue;
            }
            emitCutNode(ni, node);
        }
        return;
    }

    // Top-down traversal. A cluster that is too coarse is refined by opening the group that created
    // it; that group's children all use the group's sphere/error as their parent bounds, so they
    // pass the parent test exactly when the flat evaluation would. Errors grow monotonically up the
    // DAG, so groups whose error is acceptable (and their whole subtrees) are never visited.
    if (scratch.groupVisitStamp.size() != groupCount) {
        scratch.groupVisitStamp.assign(groupCount, 0u);
        scratch.visitEpoch = 0u;
    }
    if (++scratch.visitEpoch == 0u) {
        std::fill(scratch.groupVisitStamp.begin(), scratch.groupVisitStamp.end(), 0u);
        scratch.visitEpoch = 1u;
    }
    const u32 epoch = scratch.visitEpoch;
    u32* const stamps = scratch.groupVisitStamp.data();
    const u32* const createdBy = trav.nodeCreatedByGroup.data();
    auto& stack = scratch.groupStack;

    const auto visitNode = [&](u32 ni) noexcept {
        const auto& node = nodes[ni];
        if (!selfErrorAcceptable(node)) {
            const u32 g = createdBy[ni];
            if (g < groupCount && stamps[g] != epoch) {
                stamps[g] = epoch;
                stack.push_back(g);
            }
            return;
        }
        if (!parentErrorTooHigh(node)) {
            return;
        }
        emitCutNode(ni, node);
    };

    for (u32 ni = trav.rootNodeStart; ni < nodeCount; ++ni) {
        visitNode(ni);
    }
    const u32 childLimit = trav.rootNodeStart;
    while (!stack.empty()) {
        const u32 g = stack.back();
        stack.pop_back();
        if (view.enableFrustumCull && !sk::overlaps(frustum, trav.groupCullSpheres[g])) {
            continue; // every meshlet below is outside the frustum
        }
        const auto& grp = asset.dagGroups[g];
        const u32 begin = std::min(grp.clusterStart, childLimit);
        const u32 end = begin + std::min(grp.clusterCount, childLimit - begin);
        for (u32 ni = begin; ni < end; ++ni) {
            visitNode(ni);
        }
    }
}

} // namespace cyprisme
