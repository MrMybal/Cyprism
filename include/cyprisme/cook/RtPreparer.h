#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/runtime/Asset.h"

namespace cyprisme {

struct RtPrepareSettings {
    /// Target number of meshlets per cluster-group BLAS range.
    u32 meshletsPerClusterGroup = 8;
    /// Preferred fallback LOD level for coarse RT shadows/reflections (clamped to asset.maxLodLevel).
    u32 preferredFallbackLod = 0;
};

/// Populates `asset.rtMetadata` (spatially coherent cluster-group BLAS ranges & dynamic update flags).
[[nodiscard]] Status prepareRtMetadata(CyprismeAsset& asset,
                                       const RtPrepareSettings& settings = {});

} // namespace cyprisme
