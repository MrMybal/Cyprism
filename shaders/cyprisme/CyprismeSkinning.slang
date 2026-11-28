// Cyprisme reference Slang GPU linear-blend skinning helper
// Uses the exact 16-byte aligned `GpuSkinWeights` layout produced by Cyprisme::Cook.

#include "CyprismeShared.slang"

namespace cyprisme {
namespace gpu {

float3 evaluateLinearBlendSkinning4(float3 basePos, GpuSkinWeights sw,
                                    StructuredBuffer<float4x4> boneSkinMatrices) {
    uint b0 = sw.boneIndices01 & 0xFFFFu;
    uint b1 = (sw.boneIndices01 >> 16u) & 0xFFFFu;
    uint b2 = sw.boneIndices23 & 0xFFFFu;
    uint b3 = (sw.boneIndices23 >> 16u) & 0xFFFFu;

    const float inv65535 = 1.0f / 65535.0f;
    float w0 = float(sw.weights01 & 0xFFFFu) * inv65535;
    float w1 = float((sw.weights01 >> 16u) & 0xFFFFu) * inv65535;
    float w2 = float(sw.weights23 & 0xFFFFu) * inv65535;
    float w3 = float((sw.weights23 >> 16u) & 0xFFFFu) * inv65535;

    float4 p = float4(basePos, 1.0f);
    float3 accum = float3(0.0f, 0.0f, 0.0f);
    if (w0 > 0.0f) accum += mul(boneSkinMatrices[b0], p).xyz * w0;
    if (w1 > 0.0f) accum += mul(boneSkinMatrices[b1], p).xyz * w1;
    if (w2 > 0.0f) accum += mul(boneSkinMatrices[b2], p).xyz * w2;
    if (w3 > 0.0f) accum += mul(boneSkinMatrices[b3], p).xyz * w3;
    return accum;
}

} // namespace gpu
} // namespace cyprisme
