#include "detail/Trace.h"
#include "cyprisme/runtime/DagSelector.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <span>
#include <utility>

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

/// `nodeCreatedByGroup` of an asset without a `DagTraversal` section: the clusters a group produced
/// carry its error and its sphere, bit for bit. Groups with the same values open together for every
/// view, so they stand for one another (`representative`, the first of them).
void deriveCreatingGroups(const CyprismeAsset& asset, std::vector<u32>& createdBy,
                          std::vector<u32>& representative) {
    using Key = std::array<u32, 5>;
    const auto keyOf = [](const gpu::Float4& sphere, float error) {
        return Key{std::bit_cast<u32>(error), std::bit_cast<u32>(sphere.x), std::bit_cast<u32>(sphere.y),
                   std::bit_cast<u32>(sphere.z), std::bit_cast<u32>(sphere.w)};
    };
    const u32 groupCount = static_cast<u32>(asset.dagGroups.size());
    std::vector<std::pair<Key, u32>> keys;
    keys.reserve(groupCount);
    for (u32 g = 0; g < groupCount; ++g) {
        keys.emplace_back(keyOf(asset.dagGroups[g].boundingSphere, asset.dagGroups[g].groupError), g);
    }
    std::sort(keys.begin(), keys.end());
    representative.assign(groupCount, 0u);
    for (std::size_t i = 0; i < keys.size(); ++i) {
        representative[keys[i].second] =
            i > 0u && keys[i].first == keys[i - 1u].first ? representative[keys[i - 1u].second] : keys[i].second;
    }
    createdBy.assign(asset.dagNodes.size(), kInvalidId);
    for (std::size_t n = 0; n < createdBy.size(); ++n) {
        const auto& node = asset.dagNodes[n];
        if (node.lodLevel == 0u) {
            continue;
        }
        const Key key = keyOf(node.boundingSphere, node.error);
        const auto it = std::lower_bound(keys.begin(), keys.end(), key,
                                         [](const auto& entry, const Key& k) { return entry.first < k; });
        if (it != keys.end() && it->first == key) {
            createdBy[n] = it->second;
        }
    }
}

[[nodiscard]] inline bool testBit(const std::vector<u32>& bits, u32 i) noexcept {
    return ((bits[i >> 5u] >> (i & 31u)) & 1u) != 0u;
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

void computeOpenableGroups(const CyprismeAsset& asset, std::span<const u8> residentPageMask,
                           std::vector<u32>& outBits) {
    const u32 groupCount = static_cast<u32>(asset.dagGroups.size());
    const std::size_t nodeCount = asset.dagNodes.size();
    outBits.assign((static_cast<std::size_t>(groupCount) + 31u) / 32u, 0xFFFFFFFFu);
    if ((groupCount & 31u) != 0u) {
        outBits.back() = (1u << (groupCount & 31u)) - 1u;
    }
    const auto resident = [&](u32 page) { return page < residentPageMask.size() && residentPageMask[page] != 0u; };
    bool allResident = true;
    for (u32 p = 0; p < static_cast<u32>(asset.pageTable.size()) && allResident; ++p) {
        allResident = resident(p);
    }
    if (allResident || groupCount == 0u) {
        return;
    }

    std::vector<u32> derived;
    std::vector<u32> representative;
    const u32* createdBy = asset.dagTraversal.nodeCreatedByGroup.data();
    if (asset.dagTraversal.nodeCreatedByGroup.size() != nodeCount) {
        deriveCreatingGroups(asset, derived, representative);
        createdBy = derived.data();
    }
    const auto groupOf = [&](u32 g) { return representative.empty() ? g : representative[g]; };

    // A closed group closes every group that produced one of its children. The nodes are sorted by
    // group and a group comes after those below it, so one descending pass goes through the whole
    // DAG; the loop is for an order the file does not promise.
    const auto close = [&outBits](u32 g) { outBits[g >> 5u] &= ~(1u << (g & 31u)); };
    for (const auto& node : asset.dagNodes) {
        if (node.groupIndex < groupCount && !resident(node.pageIndex)) {
            close(groupOf(node.groupIndex));
        }
    }
    bool changed = true;
    for (u32 pass = 0; changed && pass < 64u; ++pass) {
        changed = false;
        for (std::size_t n = nodeCount; n-- > 0u;) {
            const u32 above = asset.dagNodes[n].groupIndex;
            const u32 below = createdBy[n];
            if (above < groupCount && below < groupCount && !testBit(outBits, groupOf(above)) &&
                testBit(outBits, groupOf(below))) {
                close(groupOf(below));
                changed = true;
            }
        }
    }
    if (changed) { // no cooked DAG is that deep: a damaged one keeps its coarsest clusters
        std::fill(outBits.begin(), outBits.end(), 0u);
    }
    for (u32 g = 0; g < groupCount && !representative.empty(); ++g) {
        if (!testBit(outBits, groupOf(g))) {
            close(g);
        }
    }
}

void selectDagCut(const CyprismeAsset& asset, const DagViewParams& view,
                  DagSelectionScratch& scratch) noexcept {
    CYI_SCOPE("Cyprisme.Runtime.SelectDag");
    scratch.clear();
    const sk::Frustum frustum = view.frustum;
    const sk::Vec3 camera = view.cameraLocalPos;

    const bool useMask = (view.residentPageMask != nullptr && view.residentPageMaskSize > 0u);
    if (useMask) {
        // Sized every call (allocation-free once reserved) so page requests are never dropped.
        scratch.pagePriorities.assign(asset.pageTable.size(), 0.0f);
    }
    const auto isResident = [&](u32 pageIdx) noexcept -> bool {
        if (!useMask) {
            return true;
        }
        return pageIdx < view.residentPageMaskSize && view.residentPageMask[pageIdx] != 0u;
    };
    // The view needs this page: requested when it is missing, used when it is there. `error`: what stays
    // on screen without it. The array is empty without a mask.
    constexpr float kNothingStandsForIt = std::numeric_limits<float>::max();
    const auto needPage = [&](u32 pageIdx, float error) noexcept {
        if (pageIdx >= scratch.pagePriorities.size()) {
            return;
        }
        float& priority = scratch.pagePriorities[pageIdx];
        if (priority == 0.0f) {
            (isResident(pageIdx) ? scratch.usedPages : scratch.requestedPages).push_back(pageIdx);
        }
        priority = sk::max(priority, sk::max(error, std::numeric_limits<float>::min()));
    };
    const auto sortRequests = [&]() noexcept {
        std::sort(scratch.requestedPages.begin(), scratch.requestedPages.end(), [&](u32 a, u32 b) {
            const float pa = scratch.pagePriorities[a];
            const float pb = scratch.pagePriorities[b];
            return pa != pb ? pa > pb : a < b;
        });
    };

    // Non-DAG fallback: select all resident LOD0 meshlets. Nothing coarser can stand for a missing
    // page: it is requested.
    if (asset.dagNodes.empty()) {
        for (const auto& desc : asset.pageTable) {
            needPage(desc.pageIndex, kNothingStandsForIt);
        }
        sortRequests();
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

    buildResidentPageLookup(asset, scratch.pageLookup);
    const auto* const* pageLut = scratch.pageLookup.data();
    const u32 pageLutSize = static_cast<u32>(scratch.pageLookup.size());

    const float tau = view.maxErrorPixels;
    const u32 nodeCount = static_cast<u32>(asset.dagNodes.size());
    const u32 groupCount = static_cast<u32>(asset.dagGroups.size());
    const gpu::GpuDagNode* nodes = asset.dagNodes.data();
    const DagTraversalData& trav = asset.dagTraversal;

    // The groups the pages in memory let open, computed again when the asset or its residency
    // changes. An asset that was never written has no content hash to tell it from another one at
    // the same address: computed at every call.
    if (useMask) {
        const std::span<const u8> mask(view.residentPageMask, view.residentPageMaskSize);
        const bool sameAsset = asset.contentHash64 != 0u && scratch.openableForContentHash == asset.contentHash64 &&
                               scratch.openableForNodes == nodes &&
                               scratch.openableGroupBits.size() == (static_cast<std::size_t>(groupCount) + 31u) / 32u;
        if (!sameAsset || !std::equal(mask.begin(), mask.end(), scratch.openableForMask.begin(),
                                      scratch.openableForMask.end())) {
            computeOpenableGroups(asset, mask, scratch.openableGroupBits);
            scratch.openableForMask.assign(mask.begin(), mask.end());
            scratch.openableForContentHash = asset.contentHash64;
            scratch.openableForNodes = nodes;
        }
    }
    const auto isOpenable = [&](u32 g) noexcept { return !useMask || testBit(scratch.openableGroupBits, g); };

    // Visibility culling of a cluster of the cut, then selection.
    const auto emitCutNode = [&](u32 ni, const gpu::GpuDagNode& node) noexcept {
        if (!isResident(node.pageIndex)) {
            return; // a root cluster: the others are drawn only when their page is resident
        }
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

    // The cut. A group is wanted when its projected error is too high (> tau), and opened when it is
    // wanted and openable. A cluster is drawn iff the group that contains it is opened (or it is a
    // root) and the group that produced it is not (or it is a LOD 0 cluster). Every cluster on both
    // sides of a group reads the same bits, error and sphere, and an opened group has only opened
    // groups above it: no crack, no hole. With every page in memory this is the exact Nanite
    // predicate: own error acceptable, parent error too high.
    const auto selfErrorAcceptable = [&](const gpu::GpuDagNode& node) noexcept {
        return computeProjectedErrorPixels(sphereOf(node.boundingSphere), node.error, view) <= tau;
    };
    const auto parentErrorOf = [&](const gpu::GpuDagNode& node) noexcept {
        return computeProjectedErrorPixels(sphereOf(node.parentBoundingSphere), node.parentError, view);
    };

    const bool hasCreators = trav.nodeCreatedByGroup.size() == nodeCount;
    const bool hierarchical = !view.forceFlatTraversal && hasCreators && nodeCount != 0u &&
                              trav.groupCullSpheres.size() == groupCount &&
                              trav.rootNodeStart <= nodeCount;

    if (!hierarchical) {
        const u32* createdBy = trav.nodeCreatedByGroup.data();
        std::vector<u32> derived;
        if (useMask && !hasCreators) {
            std::vector<u32> representative;
            deriveCreatingGroups(asset, derived, representative);
            createdBy = derived.data();
        }
        for (u32 ni = 0; ni < nodeCount; ++ni) {
            const auto& node = nodes[ni];
            if (!useMask) {
                // Evaluated lazily: most nodes fail the first test, so the parent sphere is rarely
                // touched.
                if (selfErrorAcceptable(node) && parentErrorOf(node) > tau) {
                    emitCutNode(ni, node);
                }
                continue;
            }
            const bool isRoot = node.groupIndex >= groupCount;
            const float parentError = isRoot ? kNothingStandsForIt : parentErrorOf(node);
            if (!isRoot && !(parentError > tau)) {
                continue; // finer than the view needs
            }
            needPage(node.pageIndex, parentError);
            if (!isRoot && !isOpenable(node.groupIndex)) {
                continue; // a coarser cluster stands for it
            }
            const u32 below = createdBy[ni];
            if (below < groupCount && isOpenable(below) && !selfErrorAcceptable(node)) {
                continue; // its finer clusters are drawn
            }
            emitCutNode(ni, node);
        }
        sortRequests();
        return;
    }

    // Top-down traversal. A cluster that is too coarse is refined by opening the group that created
    // it; that group's children all use the group's sphere/error as their parent bounds, so they
    // pass the parent test exactly when the flat evaluation would. Errors grow monotonically up the
    // DAG, so groups whose error is acceptable (and their whole subtrees) are never visited.
    // A wanted group that is not openable is visited as well, for its page requests.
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

    // `drawable`: the group that contains the node is opened, or the node is a root. `parentError`: the
    // projected error of that group.
    const auto visitNode = [&](u32 ni, bool drawable, float parentError) noexcept {
        const auto& node = nodes[ni];
        needPage(node.pageIndex, parentError);
        const u32 g = createdBy[ni];
        if (g < groupCount && !selfErrorAcceptable(node)) {
            if (stamps[g] != epoch) {
                stamps[g] = epoch;
                stack.push_back(g);
            }
            if (isOpenable(g)) {
                return;
            }
        }
        if (drawable) {
            emitCutNode(ni, node);
        }
    };

    for (u32 ni = trav.rootNodeStart; ni < nodeCount; ++ni) {
        visitNode(ni, true, kNothingStandsForIt);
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
        const bool drawable = isOpenable(g);
        const float error = computeProjectedErrorPixels(sphereOf(grp.boundingSphere), grp.groupError, view);
        for (u32 ni = begin; ni < end; ++ni) {
            visitNode(ni, drawable, error);
        }
    }
    sortRequests();
}

} // namespace cyprisme
