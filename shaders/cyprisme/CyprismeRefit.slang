// Cyprisme reference Slang GPU meshlet bounds refit helper
// Produces tight `GpuMeshletBounds` matching CPU/SIMD `refitMeshletBounds`.

#include "CyprismeShared.slang"

namespace cyprisme {
namespace gpu {

uint meshletLocalIndex(StructuredBuffer<uint> meshletTriangles, uint byteIndex) {
    return (meshletTriangles[byteIndex >> 2u] >> ((byteIndex & 3u) * 8u)) & 0xFFu;
}

float3 meshletFaceCross(GpuMeshlet meshlet, uint t, StructuredBuffer<uint> meshletVertices,
                        StructuredBuffer<uint> meshletTriangles,
                        StructuredBuffer<float4> deformedPositions) {
    uint base = meshlet.triangleOffset + t * 3u;
    float3 p0 = deformedPositions[meshletVertices[meshlet.vertexOffset + meshletLocalIndex(meshletTriangles, base + 0u)]].xyz;
    float3 p1 = deformedPositions[meshletVertices[meshlet.vertexOffset + meshletLocalIndex(meshletTriangles, base + 1u)]].xyz;
    float3 p2 = deformedPositions[meshletVertices[meshlet.vertexOffset + meshletLocalIndex(meshletTriangles, base + 2u)]].xyz;
    return cross(p1 - p0, p2 - p0);
}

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

/// Backface normal cone of a deformed meshlet, same algorithm and convention as the CPU
/// `refitMeshletBounds(..., recomputeNormalCones = true)`: axis = normalized sum of face cross
/// products, half-angle from the smallest cos(normal, axis). `meshletTriangles` holds the page's
/// 8-bit local triangle indices packed 4 per uint (little-endian). Returns {0,0,1,1} (never
/// culled) for double-sided meshlets or cones too wide to be useful.
float4 computeMeshletNormalConeFromPositions(GpuMeshlet meshlet,
                                             StructuredBuffer<uint> meshletVertices,
                                             StructuredBuffer<uint> meshletTriangles,
                                             StructuredBuffer<float4> deformedPositions) {
    const float4 disabled = float4(0.0f, 0.0f, 1.0f, 1.0f);
    if (meshlet.triangleCount == 0u || (meshlet.flags & 8u) != 0u) { // SurfaceFlags::DoubleSided
        return disabled;
    }
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    for (uint t = 0; t < meshlet.triangleCount; ++t) {
        float3 c = meshletFaceCross(meshlet, t, meshletVertices, meshletTriangles, deformedPositions);
        sum += c;
    }
    float slen2 = dot(sum, sum);
    if (!(slen2 > 0.0f)) {
        return disabled;
    }
    float3 axis = sum * rsqrt(slen2);
    float minRatio = 1.0f;
    for (uint t = 0; t < meshlet.triangleCount; ++t) {
        float3 c = meshletFaceCross(meshlet, t, meshletVertices, meshletTriangles, deformedPositions);
        float l2 = dot(c, c);
        if (!(l2 > 0.0f)) {
            continue;
        }
        float d = dot(c, axis);
        if (!(d > 0.0f)) {
            return disabled;
        }
        minRatio = min(minRatio, (d * d) / l2);
    }
    float mindp = sqrt(minRatio) - 1e-4f;
    if (!(mindp > 0.1f)) {
        return disabled;
    }
    return float4(axis, sqrt(1.0f - mindp * mindp));
}

/// `computeMeshletBoundsFromPositions` plus the recomputed normal cone.
GpuMeshletBounds computeMeshletBoundsAndConeFromPositions(GpuMeshlet meshlet,
                                                          StructuredBuffer<uint> meshletVertices,
                                                          StructuredBuffer<uint> meshletTriangles,
                                                          StructuredBuffer<float4> deformedPositions) {
    GpuMeshletBounds b = computeMeshletBoundsFromPositions(meshlet, meshletVertices, deformedPositions);
    b.normalCone = computeMeshletNormalConeFromPositions(meshlet, meshletVertices, meshletTriangles,
                                                         deformedPositions);
    return b;
}

} // namespace gpu
} // namespace cyprisme
