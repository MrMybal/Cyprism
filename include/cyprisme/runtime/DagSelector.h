#pragma once

#include "cyprisme/core/Types.h"
#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Vec3.h>
#include "cyprisme/runtime/Asset.h"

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
    /// If empty, all pages are assumed resident.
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
    std::vector<u32> requestedPages;
    std::vector<u8> requestedPageSeen;
    /// Dense `pageIndex -> resident page` table rebuilt per call (O(pages), replaces linear lookups).
    std::vector<const MeshletPageData*> pageLookup;
    /// Top-down traversal state: pending groups and per-group visit stamps (never cleared, so
    /// starting a traversal is O(1)).
    std::vector<u32> groupStack;
    std::vector<u32> groupVisitStamp;
    u32 visitEpoch = 0;

    void reserveForAsset(const CyprismeAsset& asset) {
        selectedClusters.reserve(asset.dagNodes.size());
        requestedPages.reserve(asset.pageTable.size());
        requestedPageSeen.reserve(asset.pageTable.size());
        pageLookup.reserve(asset.pageTable.size());
        groupStack.reserve(asset.dagGroups.size());
        groupVisitStamp.reserve(asset.dagGroups.size());
    }

    void clear() noexcept {
        selectedClusters.clear();
        requestedPages.clear();
        requestedPageSeen.clear();
        pageLookup.clear();
        groupStack.clear();
    }
};

/// Computes screen-space projected error in pixels for a bounding sphere and geometric error.
[[nodiscard]] float computeProjectedErrorPixels(const cyskalyr::Sphere& sphere, float geometricError,
                                                const DagViewParams& view) noexcept;

/// Selects a mathematically crack-free cut of the Cluster DAG for the given view.
/// With `asset.dagTraversal` (format 1.2+) the cost is proportional to the visited part of the
/// DAG (groups too coarse for the view and their children), not to the total node count.
/// Performs ZERO heap allocations if `scratch.reserveForAsset(asset)` was called beforehand
/// (and the same scratch is reused for the same asset).
void selectDagCut(const CyprismeAsset& asset, const DagViewParams& view,
                  DagSelectionScratch& scratch) noexcept;

} // namespace cyprisme
