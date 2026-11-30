#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/runtime/Asset.h"

#include <span>
#include <vector>

namespace cyprisme {

struct SkeletalCookSettings {
    /// Minimum weight threshold for a bone to be registered in a meshlet's bone list.
    float minBoneWeight = 1e-4f;
    /// Conservative multiplicative margin applied to bind-pose meshlet envelope spheres.
    float envelopeMarginScale = 1.05f;
    /// Length (cm) below which a morph target position delta is pruned as zero. Normal deltas,
    /// which have no unit, are pruned below 1e-6.
    float morphDeltaEpsilon = 1e-4f;
};

/// Populates `asset.skeletal` (bones, per-meshlet bone ranges & conservative envelopes) and
/// compacts `asset.morphTargets` from the cleaned source mesh and cooked pages.
/// `pageVertexMaps[p]` (source vertex index of each vertex of page `p`, from
/// `packClustersIntoPage`) remaps morph deltas to page-local vertices; without it the deltas keep
/// source-mesh indices (legacy layout, not applicable to pages).
[[nodiscard]] Status cookSkeletalAndMorphs(
    const CleanedMesh& cleaned, CyprismeAsset& asset, const SkeletalCookSettings& settings = {},
    std::span<const std::vector<u32>> pageVertexMaps = {});

} // namespace cyprisme
