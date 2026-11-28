#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/runtime/Asset.h"

namespace cyprisme {

struct SkeletalCookSettings {
    /// Minimum weight threshold for a bone to be registered in a meshlet's bone list.
    float minBoneWeight = 1e-4f;
    /// Conservative multiplicative margin applied to bind-pose meshlet envelope spheres.
    float envelopeMarginScale = 1.05f;
    /// Threshold below which morph target deltas are pruned as zero.
    float morphDeltaEpsilon = 1e-6f;
};

/// Populates `asset.skeletal` (bones, per-meshlet bone ranges & conservative envelopes) and
/// compacts `asset.morphTargets` from the cleaned source mesh and cooked pages.
[[nodiscard]] Status cookSkeletalAndMorphs(const CleanedMesh& cleaned, CyprismeAsset& asset,
                                           const SkeletalCookSettings& settings = {});

} // namespace cyprisme
