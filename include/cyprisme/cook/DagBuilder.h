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
};

struct BuiltDagResult {
    u32 maxLodLevel = 0;
    std::vector<gpu::GpuClusterGroup> groups;
    std::vector<gpu::GpuDagNode> nodes;
    std::vector<MeshletPageData> pages;
    std::vector<StreamingPageDesc> pageTable;
};

/// Builds a deterministic, crack-free virtualized Cluster DAG and partitions it into streaming pages.
[[nodiscard]] Result<BuiltDagResult> buildClusterDag(
    const CleanedMesh& cleaned, const BuiltMeshletSet& lod0Meshlets,
    const QuantizationConfig& quantization, MeshFlags meshFlags,
    const DagBuildSettings& settings = {});

} // namespace cyprisme
