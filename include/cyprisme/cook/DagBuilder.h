#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/cook/MeshletBuilder.h"
#include "cyprisme/runtime/Asset.h"

#include <vector>

namespace cyprisme {

struct DagBuildSettings {
    MeshletBuildSettings meshlet{};
    u32 targetGroupSize = 4;
    u32 maxLodLevels = 12;
    u32 targetPageSizeBytes = 128u * 1024u;
    float simplifyTargetRatio = 0.5f;
    /// Workers for per-group simplification and page packing (0 = every lane of `jobs`, or the
    /// hardware concurrency). Output is bit-identical for any value.
    u32 workerThreadCount = 0;
    /// Runs the parallel loops (see ICookJobs). Null: a CookThreadPool created for this call when
    /// more than one worker is wanted. The host's own jobs mean Cyprisme creates no thread.
    ICookJobs* jobs = nullptr;
    /// Also return each page's local -> source vertex table (needed to remap morph targets).
    bool keepPageVertexMaps = false;
};

struct BuiltDagResult {
    u32 maxLodLevel = 0;
    std::vector<gpu::GpuClusterGroup> groups;
    std::vector<gpu::GpuDagNode> nodes;
    DagTraversalData traversal;
    /// Per page: source vertex index of each page vertex (only if `keepPageVertexMaps`).
    std::vector<std::vector<u32>> pageVertexMaps;
    std::vector<MeshletPageData> pages;
    std::vector<StreamingPageDesc> pageTable;
};

/// Builds a deterministic, crack-free virtualized Cluster DAG and partitions it into streaming pages.
[[nodiscard]] Result<BuiltDagResult> buildClusterDag(
    const CleanedMesh& cleaned, const BuiltMeshletSet& lod0Meshlets,
    const QuantizationConfig& quantization, MeshFlags meshFlags,
    const DagBuildSettings& settings = {});

/// Same as above, but consumes the LOD 0 meshlets instead of deep-copying them.
[[nodiscard]] Result<BuiltDagResult> buildClusterDag(
    const CleanedMesh& cleaned, BuiltMeshletSet&& lod0Meshlets,
    const QuantizationConfig& quantization, MeshFlags meshFlags,
    const DagBuildSettings& settings = {});

} // namespace cyprisme
