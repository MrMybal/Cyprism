// Cyprisme reference Slang GPU meshlet bounds refit helper
// Produces tight `GpuMeshletBounds` matching CPU/SIMD `refitMeshletBounds`.

#include "CyprismeShared.slang"

namespace cyprisme {
namespace gpu {

GpuMeshletBounds computeMeshletBoundsFromPositions(GpuMeshlet meshlet,
                                                   StructuredBuffer<uint> meshletVertices,
                                                   StructuredBuffer<float4> deformedPositions) {
    float3 bMin = float3(3.402823466e+38f, 3.402823466e+38f, 3.402823466e+38f);
    float3 bMax = float3(-3.402823466e+38f, -3.402823466e+38f, -3.402823466e+38f);

    for (uint v = 0; v < meshlet.vertexCount; ++v) {
        uint pv = meshletVertices[meshlet.vertexOffset + v];
        float3 p = deformedPositions[pv].xyz;
        bMin = min(bMin, p);
        bMax = max(bMax, p);
    }

    float3 center = (bMin + bMax) * 0.5f;
    float maxDistSq = 0.0f;
    for (uint v = 0; v < meshlet.vertexCount; ++v) {
        uint pv = meshletVertices[meshlet.vertexOffset + v];
        float3 d = deformedPositions[pv].xyz - center;
        maxDistSq = max(maxDistSq, dot(d, d));
    }

    GpuMeshletBounds outBounds;
    outBounds.boundingSphere = float4(center, sqrt(maxDistSq));
    outBounds.normalCone = float4(0.0f, 0.0f, 1.0f, 1.0f);
    return outBounds;
}

} // namespace gpu
} // namespace cyprisme
