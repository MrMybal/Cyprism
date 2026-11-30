#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/runtime/Asset.h"

namespace cyprisme {

struct ProxyBuildSettings {
    float targetTriangleRatio = 0.25f;
    /// Relative to the size of the mesh (meshoptimizer's error), not a length.
    float targetError = 0.02f;
    bool preserveAlphaTestUvs = true;
};

/// Builds a simplified, seam-welded collision proxy filtered strictly on `SurfaceFlags::BlocksCollision`.
[[nodiscard]] Result<ProxyMeshData> buildCollisionProxy(const CleanedMesh& cleaned,
                                                        const ProxyBuildSettings& settings = {});

/// Builds a simplified visibility proxy filtered strictly on `SurfaceFlags::BlocksVisibility`,
/// preserving UV0 for `SurfaceFlags::AlphaTested` surfaces when requested.
[[nodiscard]] Result<ProxyMeshData> buildVisibilityProxy(const CleanedMesh& cleaned,
                                                         const ProxyBuildSettings& settings = {});

} // namespace cyprisme
