#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/cook/MeshletBuilder.h"
#include "cyprisme/runtime/Asset.h"

namespace cyprisme {

struct CookSettings {
    CleanSettings clean{};
    MeshletBuildSettings meshlet{};
    PositionQuantizationMode positionQuantization = PositionQuantizationMode::Unorm16;
    bool uvUseFloat16 = true;
    bool dynamicPositions = false;
    bool buildClusterDag = false;
    u32 targetPageSizeBytes = 128u * 1024u;
    bool buildRtMetadata = true;
    bool buildCollisionProxy = false;
    float collisionProxyTargetRatio = 0.25f;
    /// Relative to the size of the mesh (meshoptimizer's error), not a length.
    float collisionProxyTargetError = 0.02f;
    bool buildVisibilityProxy = false;
    float visibilityProxyTargetRatio = 0.5f;
    /// Relative to the size of the mesh (meshoptimizer's error), not a length.
    float visibilityProxyTargetError = 0.01f;
    /// Workers used inside one cook (0 = every lane of `jobs`, or the hardware concurrency;
    /// 1 = single-threaded). The cooked asset is bit-identical for any value.
    u32 workerThreadCount = 0;
    /// Runs every parallel loop of the cook, and the proxies next to the meshlets (see ICookJobs).
    /// Null: a CookThreadPool created once for this cook when more than one worker is wanted.
    /// The host's own jobs mean Cyprisme creates no thread. `cookMeshBatch` uses them as well.
    ICookJobs* jobs = nullptr;
};

struct CookedResult {
    CyprismeAsset asset;
    CleanStats cleanStats{};
};

/// Runs the deterministic Cyprisme cooking pipeline from `RawMesh` to `CyprismeAsset`.
[[nodiscard]] Result<CookedResult> cookMesh(const RawMesh& input,
                                            const CookSettings& settings = {});

} // namespace cyprisme
