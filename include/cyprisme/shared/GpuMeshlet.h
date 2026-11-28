#ifndef CYPRISME_SHARED_GPU_MESHLET_H
#define CYPRISME_SHARED_GPU_MESHLET_H

#include "GpuCommon.h"

CYPRISME_SHARED_NAMESPACE_BEGIN

/// GPU-ready meshlet descriptor (64 bytes, 16-byte aligned).
struct CYPRISME_ALIGN16 GpuMeshlet {
    CYPRISME_U32 vertexOffset;
    CYPRISME_U32 triangleOffset;
    CYPRISME_U32 vertexCount;
    CYPRISME_U32 triangleCount;

    /// xyz = bounding sphere center, w = radius.
    CYPRISME_FLOAT4 boundingSphere;

    /// xyz = normal cone axis, w = cone cutoff (cos(halfAngle + pi/2)).
    CYPRISME_FLOAT4 normalCone;

    CYPRISME_U32 materialIndex;
    CYPRISME_U32 groupIndex;
    CYPRISME_U32 flags;
    CYPRISME_U32 pageIndex;
};

/// Compact culling bounds used in batch SIMD/Compute refit & frustum culling (32 bytes, 16-byte aligned).
struct CYPRISME_ALIGN16 GpuMeshletBounds {
    CYPRISME_FLOAT4 boundingSphere;
    CYPRISME_FLOAT4 normalCone;
};

/// Cluster group descriptor in the virtualized DAG (64 bytes, 16-byte aligned).
struct CYPRISME_ALIGN16 GpuClusterGroup {
    /// xyz = parent bounding sphere center, w = parent radius (encloses all child clusters).
    CYPRISME_FLOAT4 boundingSphere;

    /// Geometric simplification error of this group (monotonically >= child errors).
    CYPRISME_F32 groupError;
    /// Maximum error among child groups that feed into this group.
    CYPRISME_F32 parentError;
    CYPRISME_U32 lodLevel;
    CYPRISME_U32 clusterStart;

    CYPRISME_U32 clusterCount;
    CYPRISME_U32 parentGroupIndex;
    CYPRISME_U32 pageIndex;
    CYPRISME_U32 flags;

    CYPRISME_FLOAT4 aabbMinPad;
};

/// Hierarchy node for top-down DAG traversal & culling (64 bytes, 16-byte aligned).
struct CYPRISME_ALIGN16 GpuDagNode {
    CYPRISME_FLOAT4 boundingSphere;
    CYPRISME_FLOAT4 parentBoundingSphere;

    CYPRISME_F32 error;
    CYPRISME_F32 parentError;
    CYPRISME_U32 childOffset;
    CYPRISME_U32 childCount;

    CYPRISME_U32 groupIndex;
    CYPRISME_U32 pageIndex;
    CYPRISME_U32 lodLevel;
    CYPRISME_U32 flags;
};

CYPRISME_STATIC_ASSERT(sizeof(GpuMeshlet) == 64, "GpuMeshlet must be 64 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuMeshlet) == 16, "GpuMeshlet must be 16-byte aligned");
CYPRISME_STATIC_ASSERT(sizeof(GpuMeshletBounds) == 32, "GpuMeshletBounds must be 32 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuMeshletBounds) == 16, "GpuMeshletBounds must be 16-byte aligned");
CYPRISME_STATIC_ASSERT(sizeof(GpuClusterGroup) == 64, "GpuClusterGroup must be 64 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuClusterGroup) == 16, "GpuClusterGroup must be 16-byte aligned");
CYPRISME_STATIC_ASSERT(sizeof(GpuDagNode) == 64, "GpuDagNode must be 64 bytes");
CYPRISME_STATIC_ASSERT(alignof(GpuDagNode) == 16, "GpuDagNode must be 16-byte aligned");

CYPRISME_SHARED_NAMESPACE_END

#endif // CYPRISME_SHARED_GPU_MESHLET_H
