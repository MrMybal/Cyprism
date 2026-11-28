#include "cyprisme/runtime/DagSelector.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cyprisme {

float computeProjectedErrorPixels(const BoundingSphere& sphere, float geometricError,
                                  const DagViewParams& view) noexcept {
    if (geometricError <= 0.0f) {
        return 0.0f;
    }
    if (geometricError >= std::numeric_limits<float>::max() * 0.5f) {
        return std::numeric_limits<float>::max();
    }
    const float centerDist = length(sphere.center - view.cameraLocalPos);
    const float surfDist = std::max(centerDist - sphere.radius, view.nearDistance);
    return (geometricError / surfDist) * view.projectionScale;
}

void selectDagCut(const CyprismeAsset& asset, const DagViewParams& view,
                  DagSelectionScratch& scratch) noexcept {
    scratch.clear();

    // Non-DAG fallback: select all resident LOD0 meshlets
    if (asset.dagNodes.empty()) {
        for (const auto& page : asset.pages) {
            if (view.residentPageMask && page.pageIndex < view.residentPageMaskSize &&
                view.residentPageMask[page.pageIndex] == 0u) {
                continue;
            }
            for (u32 mIdx = 0; mIdx < static_cast<u32>(page.meshlets.size()); ++mIdx) {
                const auto& m = page.meshlets[mIdx];
                if (view.enableFrustumCull) {
                    const BoundingSphere bs{{m.boundingSphere.x, m.boundingSphere.y,
                                             m.boundingSphere.z},
                                            m.boundingSphere.w};
                    if (!view.frustum.intersectsSphere(bs)) {
                        continue;
                    }
                }
                if (view.enableConeCull) {
                    const Vec3 delta{m.boundingSphere.x - view.cameraLocalPos.x,
                                     m.boundingSphere.y - view.cameraLocalPos.y,
                                     m.boundingSphere.z - view.cameraLocalPos.z};
                    const float dist = length(delta);
                    const Vec3 axis{m.normalCone.x, m.normalCone.y, m.normalCone.z};
                    if (dot(delta, axis) >= m.normalCone.w * dist + m.boundingSphere.w) {
                        continue;
                    }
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
    for (u32 ni = 0; ni < nodeCount; ++ni) {
        const auto& node = nodes[ni];

        // Exact crack-free Nanite cut predicate:
        // Select cluster iff its own error is acceptable (<= tau) AND its parent's error is too high (> tau).
        // Evaluated lazily: most nodes fail the first test, so the parent sphere is rarely touched.
        const BoundingSphere selfSphere{
            {node.boundingSphere.x, node.boundingSphere.y, node.boundingSphere.z},
            node.boundingSphere.w,
        };
        if (!(computeProjectedErrorPixels(selfSphere, node.error, view) <= tau)) {
            continue;
        }
        const BoundingSphere parentSphere{
            {node.parentBoundingSphere.x, node.parentBoundingSphere.y, node.parentBoundingSphere.z},
            node.parentBoundingSphere.w,
        };
        if (!(computeProjectedErrorPixels(parentSphere, node.parentError, view) > tau)) {
            continue;
        }

        // Streaming residency check
        if (!isResident(node.pageIndex)) {
            recordPageRequest(node.pageIndex);
            continue;
        }

        // Optional visibility culling (only applied to resident selected clusters)
        const MeshletPageData* page = node.pageIndex < pageLutSize
                                          ? pageLut[node.pageIndex]
                                          : asset.findResidentPage(node.pageIndex);
        if (page && node.childOffset < page->meshlets.size()) {
            const auto& m = page->meshlets[node.childOffset];
            if (view.enableFrustumCull) {
                const BoundingSphere mSphere{
                    {m.boundingSphere.x, m.boundingSphere.y, m.boundingSphere.z},
                    m.boundingSphere.w,
                };
                if (!view.frustum.intersectsSphere(mSphere)) {
                    continue;
                }
            }
            if (view.enableConeCull) {
                const Vec3 delta{m.boundingSphere.x - view.cameraLocalPos.x,
                                 m.boundingSphere.y - view.cameraLocalPos.y,
                                 m.boundingSphere.z - view.cameraLocalPos.z};
                const float dist = length(delta);
                const Vec3 axis{m.normalCone.x, m.normalCone.y, m.normalCone.z};
                if (dot(delta, axis) >= m.normalCone.w * dist + m.boundingSphere.w) {
                    continue;
                }
            }
        }

        scratch.selectedClusters.push_back(
            {node.pageIndex, node.childOffset, ni, node.lodLevel});
    }
}

} // namespace cyprisme
