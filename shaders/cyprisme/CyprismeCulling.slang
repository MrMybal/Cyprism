// Cyprisme reference Slang GPU culling & Cluster DAG cut evaluation
// Matches CPU `DagSelector.cpp` and SIMD `DynamicRefit.cpp` predicates 1:1.

#include "CyprismeShared.slang"

namespace cyprisme {
namespace gpu {

struct GpuFrustumPlanes {
    float4 planes[6];
};

struct GpuDagViewParams {
    float3 cameraLocalPos;
    float projectionScale;
    float maxErrorPixels;
    float nearDistance;
    uint enableFrustumCull;
    uint enableConeCull;
};

bool intersectsFrustumSphere(GpuFrustumPlanes frustum, float4 sphere) {
    [unroll]
    for (uint i = 0; i < 6; ++i) {
        float dist = dot(frustum.planes[i].xyz, sphere.xyz) + frustum.planes[i].w;
        if (dist < -sphere.w) {
            return false;
        }
    }
    return true;
}

bool isMeshletBoundsVisible(GpuMeshletBounds b, GpuFrustumPlanes frustum, float3 cameraLocalPos,
                            bool enableConeCull) {
    if (!intersectsFrustumSphere(frustum, b.boundingSphere)) {
        return false;
    }
    if (enableConeCull && b.normalCone.w < 1.0f) {
        float3 delta = b.boundingSphere.xyz - cameraLocalPos;
        float dist = length(delta);
        if (dot(delta, b.normalCone.xyz) >= b.normalCone.w * dist + b.boundingSphere.w) {
            return false;
        }
    }
    return true;
}

float computeProjectedErrorPixelsGpu(float4 sphere, float geometricError, GpuDagViewParams view) {
    if (geometricError <= 0.0f) {
        return 0.0f;
    }
    if (geometricError >= 1.0e30f) {
        return 1.0e30f;
    }
    float centerDist = length(sphere.xyz - view.cameraLocalPos);
    float surfDist = max(centerDist - sphere.w, view.nearDistance);
    return (geometricError / surfDist) * view.projectionScale;
}

bool isDagNodeInCut(GpuDagNode node, GpuDagViewParams view) {
    float selfErr = computeProjectedErrorPixelsGpu(node.boundingSphere, node.error, view);
    float parentErr =
        computeProjectedErrorPixelsGpu(node.parentBoundingSphere, node.parentError, view);
    return (selfErr <= view.maxErrorPixels) && (parentErr > view.maxErrorPixels);
}

/// The same cut when some pages are missing: a coarser cluster is drawn in place of those that are
/// not in memory, so the surface has neither hole nor crack.
/// `aboveOpenable`: the group that contains the node (`groupIndex`) can be opened, or the node is a
/// root. `belowOpenable`: the group that created it (`nodeCreatedByGroup`) exists and can be opened.
/// Both come from `cyprisme::computeOpenableGroups`. The page of a node drawn this way is resident,
/// except for a root node when the root page is not.
/// Do not test the residency of the node alone: a node of the ideal cut that is not resident would
/// be skipped with nothing in its place.
bool isDagNodeInResidentCut(GpuDagNode node, bool aboveOpenable, bool belowOpenable,
                            GpuDagViewParams view) {
    float selfErr = computeProjectedErrorPixelsGpu(node.boundingSphere, node.error, view);
    float parentErr =
        computeProjectedErrorPixelsGpu(node.parentBoundingSphere, node.parentError, view);
    return aboveOpenable && (parentErr > view.maxErrorPixels) &&
           !(belowOpenable && !(selfErr <= view.maxErrorPixels));
}

} // namespace gpu
} // namespace cyprisme
