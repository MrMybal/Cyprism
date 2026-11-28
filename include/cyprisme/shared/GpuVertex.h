#ifndef CYPRISME_SHARED_GPU_VERTEX_H
#define CYPRISME_SHARED_GPU_VERTEX_H

#include "GpuCommon.h"

CYPRISME_SHARED_NAMESPACE_BEGIN

/// Quantized local vertex position stream (8 bytes, 16-bit per axis packed into two u32).
/// xyPacked = (qx & 0xFFFF) | (qy << 16), zPad = (qz & 0xFFFF) | (flags << 16).
struct GpuPositionQuantized {
    CYPRISME_U32 xyPacked;
    CYPRISME_U32 zFlagsPacked;
};

/// High-precision quantized position (8 bytes, 21-bit per axis packed into low/high u32).
struct GpuPositionQuantized21 {
    CYPRISME_U32 lo;
    CYPRISME_U32 hi;
};

/// Uncompressed local float3 position with explicit w padding for 16-byte GPU alignment.
struct CYPRISME_ALIGN16 GpuPositionFloat4 {
    CYPRISME_F32 x;
    CYPRISME_F32 y;
    CYPRISME_F32 z;
    CYPRISME_F32 w;
};

/// Separated shading attribute stream (16 bytes, 16-byte aligned).
/// - normalOctPacked:  SNORM16x2 octahedral normal  (low16 = nx, high16 = ny)
/// - tangentOctPacked: SNORM16x2 octahedral tangent (low16 = tx, high16 = ty)
/// - uv0Packed:        FP16x2 or UNORM16x2 primary UV
/// - colorAndFlags:    RGBA8 color (or UV1/sign bits packed when flags indicate)
struct CYPRISME_ALIGN16 GpuVertexAttribQuantized {
    CYPRISME_U32 normalOctPacked;
    CYPRISME_U32 tangentOctPacked;
    CYPRISME_U32 uv0Packed;
    CYPRISME_U32 colorAndFlags;
};

/// Extended optional UV1 + tangent sign stream (8 bytes).
struct GpuVertexAttribExtra {
    CYPRISME_U32 uv1Packed;
    CYPRISME_U32 tangentSignAndPad;
};

CYPRISME_STATIC_ASSERT(sizeof(GpuPositionQuantized) == 8, "GpuPositionQuantized must be 8 bytes");
CYPRISME_STATIC_ASSERT(sizeof(GpuPositionQuantized21) == 8, "GpuPositionQuantized21 must be 8 bytes");
CYPRISME_STATIC_ASSERT(sizeof(GpuPositionFloat4) == 16, "GpuPositionFloat4 must be 16 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuPositionFloat4) == 16, "GpuPositionFloat4 must be 16-byte aligned");
CYPRISME_STATIC_ASSERT(sizeof(GpuVertexAttribQuantized) == 16, "GpuVertexAttribQuantized must be 16 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuVertexAttribQuantized) == 16, "GpuVertexAttribQuantized must be 16-byte aligned");
CYPRISME_STATIC_ASSERT(sizeof(GpuVertexAttribExtra) == 8, "GpuVertexAttribExtra must be 8 bytes");

CYPRISME_SHARED_NAMESPACE_END

#endif // CYPRISME_SHARED_GPU_VERTEX_H
