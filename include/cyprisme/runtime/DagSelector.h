#pragma once

#include "cyprisme/core/Types.h"
#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Vec3.h>
#include "cyprisme/runtime/Asset.h"

#include <span>
#include <vector>

namespace cyprisme {

struct DagViewParams {
    /// Camera position in mesh-local space, cm (`cyskalyr::toCameraRelative` for large worlds).
    /// The default is 5 m behind the origin, looking along +X.
    cyskalyr::Vec3 cameraLocalPos{-500.0f, 0.0f, 0.0f};
    /// Vertical projection scale: `viewportHeight / (2.0f * tan(fovY * 0.5f))`.
    float projectionScale = 1080.0f;
    /// Maximum tolerated screen-space geometric error in pixels (e.g. 1.0f).
    float maxErrorPixels = 1.0f;
    /// Minimum distance clamp (cm) to avoid division by zero near the camera.
    float nearDistance = 5.0f;
    /// Optional frustum culling (in mesh-local space).
    bool enableFrustumCull = false;
    cyskalyr::Frustum frustum{};
    /// Optional backface normal-cone culling.
    bool enableConeCull = false;
    /// Optional residency bitmask indexed by `pageIndex` (1 = resident, 0 = not resident).
    /// If empty, all pages are assumed resident. Where a page is missing, the coarser clusters it
    /// refines are drawn in its place: with the root page alone, the whole surface is drawn.
    const u8* residentPageMask = nullptr;
    u32 residentPageMaskSize = 0;
    /// Debug/validation: evaluate every DAG node instead of the top-down traversal. The traversal
    /// selects the same clusters (frustum-culled subtrees additionally skip their page requests).
    bool forceFlatTraversal = false;
};

struct SelectedClusterRef {
    u32 pageIndex = 0;
    u32 localMeshletIndex = 0;
    u32 dagNodeIndex = 0;
    u32 lodLevel = 0;
};

/// Preallocatable scratch buffers enabling ZERO dynamic allocations during `selectDagCut`.
struct DagSelectionScratch {
    std::vector<SelectedClusterRef> selectedClusters;
    /// With a residency mask, the pages the view needs (the ideal cut and the clusters above it, each
    /// page once): `requestedPages` are the missing ones, the largest priority first (then by index),
    /// `usedPages` those in memory. Both go to `PageStreamer::planFrame`; a page in neither list may be
    /// evicted.
    std::vector<u32> requestedPages;
    std::vector<u32> usedPages;
    /// By `pageIndex`, for these pages: the projected error, in pixels, that stays on screen without the
    /// page (the largest float for a root page, for which nothing can stand). 0: not needed. The error grows
    /// from a cluster to those above it, so a page never comes before one it is useless without.
    /// Empty without a residency mask. For `PageStreamer::planFrame`; with several views of one asset, take
    /// the largest value of each page.
    std::vector<float> pagePriorities;
    /// Dense `pageIndex -> resident page` table rebuilt per call (O(pages), replaces linear lookups).
    std::vector<const MeshletPageData*> pageLookup;
    /// Top-down traversal state: pending groups and per-group visit stamps (never cleared, so
    /// starting a traversal is O(1)).
    std::vector<u32> groupStack;
    std::vector<u32> groupVisitStamp;
    u32 visitEpoch = 0;
    /// The groups that can be opened with the pages in memory (`computeOpenableGroups`), and the
    /// asset and the residency they were computed for: computed again only when one changes.
    std::vector<u32> openableGroupBits;
    std::vector<u8> openableForMask;
    const void* openableForNodes = nullptr;
    u64 openableForContentHash = 0;

    void reserveForAsset(const CyprismeAsset& asset) {
        selectedClusters.reserve(asset.dagNodes.size());
        requestedPages.reserve(asset.pageTable.size());
        usedPages.reserve(asset.pageTable.size());
        pagePriorities.reserve(asset.pageTable.size());
        pageLookup.reserve(asset.pageTable.size());
        groupStack.reserve(asset.dagGroups.size());
        groupVisitStamp.reserve(asset.dagGroups.size());
        openableGroupBits.reserve((asset.dagGroups.size() + 31u) / 32u);
        openableForMask.reserve(asset.pageTable.size());
    }

    void clear() noexcept {
        selectedClusters.clear();
        requestedPages.clear();
        usedPages.clear();
        pagePriorities.clear();
        pageLookup.clear();
        groupStack.clear();
    }
};

/// Computes screen-space projected error in pixels for a bounding sphere and geometric error.
[[nodiscard]] float computeProjectedErrorPixels(const cyskalyr::Sphere& sphere, float geometricError,
                                                const DagViewParams& view) noexcept;

/// Which groups of the DAG can be opened (replaced by their finer children) with the pages in
/// memory: bit `g & 31` of `outBits[g >> 5]`. A group can be opened when the pages of all its
/// children are resident and when every group above it can be opened too. The cut that opens a group
/// only if it is too coarse for the view AND openable has neither hole nor crack, and every cluster
/// of it is resident.
/// It depends on the residency only, not on the view: a host that selects on the GPU
/// (`CyprismeDagTraversal.slang`) calls it when pages arrive or leave and uploads the bits.
/// `residentPageMask`: one byte per page (0 = missing), as in `DagViewParams`. No allocation once
/// `outBits` has its size, except for an asset without `dagTraversal`.
void computeOpenableGroups(const CyprismeAsset& asset, std::span<const u8> residentPageMask,
                           std::vector<u32>& outBits);

/// Selects a mathematically crack-free cut of the Cluster DAG for the given view.
/// With a residency mask, the finest cut whose pages are all in memory is taken, never finer than
/// the view needs: no hole while a page is missing. `requestedPages` receives every missing page
/// the view needs: those of the ideal cut and those of the clusters above it, without which the
/// ideal cut cannot be reached; `usedPages` those it needs and that are in memory; `pagePriorities`
/// what each is worth on screen.
/// With `asset.dagTraversal` the cost is proportional to the visited part of the
/// DAG (groups too coarse for the view and their children), not to the total node count.
/// Performs ZERO heap allocations if `scratch.reserveForAsset(asset)` was called beforehand
/// (and the same scratch is reused for the same asset).
void selectDagCut(const CyprismeAsset& asset, const DagViewParams& view,
                  DagSelectionScratch& scratch) noexcept;

} // namespace cyprisme
