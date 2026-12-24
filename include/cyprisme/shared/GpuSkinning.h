#ifndef CYPRISME_SHARED_GPU_SKINNING_H
#define CYPRISME_SHARED_GPU_SKINNING_H

#include "GpuCommon.h"

CYPRISME_SHARED_NAMESPACE_BEGIN

/// 4-influence skinning record (16 bytes, 16-byte aligned).
/// - boneIndices01: low16 = bone0, high16 = bone1
/// - boneIndices23: low16 = bone2, high16 = bone3
/// - weights01:     UNORM16x2 weights for bone0 and bone1
/// - weights23:     UNORM16x2 weights for bone2 and bone3 (sum of 4 weights == 65535)
struct CYPRISME_ALIGN16 GpuSkinWeights {
    CYPRISME_U32 boneIndices01;
    CYPRISME_U32 boneIndices23;
    CYPRISME_U32 weights01;
    CYPRISME_U32 weights23;
};

/// 8-influence skinning record (32 bytes, 16-byte aligned).
/// The two halves are kept in two streams, MeshletPageData::skinWeights and
/// skinWeightsMore, the second only where a vertex follows more than 4 bones.
struct CYPRISME_ALIGN16 GpuSkinWeights8 {
    GpuSkinWeights low4;
    GpuSkinWeights high4;
};

/// Per-meshlet skinning metadata & conservative envelope for GPU/SIMD refit (32 bytes, 16-byte aligned).
struct CYPRISME_ALIGN16 GpuMeshletSkinInfo {
    CYPRISME_U32 boneListOffset;
    CYPRISME_U32 boneCount;
    CYPRISME_U32 firstBoneIndex;
    CYPRISME_U32 lastBoneIndex;

    /// Conservative bind-pose envelope sphere (xyz = center, w = radius).
    CYPRISME_FLOAT4 envelopeSphere;
};

CYPRISME_STATIC_ASSERT(sizeof(GpuSkinWeights) == 16, "GpuSkinWeights must be 16 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuSkinWeights) == 16, "GpuSkinWeights must be 16-byte aligned");
CYPRISME_STATIC_ASSERT(sizeof(GpuSkinWeights8) == 32, "GpuSkinWeights8 must be 32 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuSkinWeights8) == 16, "GpuSkinWeights8 must be 16-byte aligned");
CYPRISME_STATIC_ASSERT(sizeof(GpuMeshletSkinInfo) == 32, "GpuMeshletSkinInfo must be 32 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuMeshletSkinInfo) == 16, "GpuMeshletSkinInfo must be 16-byte aligned");

CYPRISME_SHARED_NAMESPACE_END

#endif // CYPRISME_SHARED_GPU_SKINNING_H
