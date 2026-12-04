#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/quantize/Quantize.h"
#include "cyprisme/runtime/Asset.h"

#include <vector>

namespace cyprisme {

struct MeshletBuildSettings {
    u32 maxVertices = 64;
    u32 maxTriangles = 64;
    float coneWeight = 0.25f;
    /// Use spatial ray-tracing friendly builder (`meshopt_buildMeshletsSpatial`).
    bool spatialSplitForRt = false;
    float spatialFillWeight = 0.5f;
    int meshletOptimizeLevel = 3;
    /// Workers (0 = every lane of `jobs`, or the hardware concurrency). Output is bit-identical for
    /// any value.
    u32 workerThreadCount = 0;
    /// Runs the parallel loops (see ICookJobs). Null: a CookThreadPool created for this call when
    /// more than one worker is wanted. The host's own jobs mean Cyprisme creates no thread.
    ICookJobs* jobs = nullptr;
    /// Submeshes with more triangles than this are spatially sorted and split into chunks of about
    /// this size, clusterized in parallel (meshlets never cross a chunk border, a negligible
    /// quality cost at this size). Depends only on the mesh, never on the thread count.
    /// 0 = never split (one serial clusterization per submesh).
    u32 parallelChunkTriangles = 131072;
};

struct BuiltCluster {
    u32 materialIndex = 0;
    u32 lodLevel = 0;
    u32 groupIndex = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    /// Global vertex indices into the cleaned `RawMesh`.
    std::vector<u32> meshletVertices;
    /// Local 8-bit triangle indices (3 * triangleCount).
    std::vector<u8> meshletTriangles;
    cyskalyr::Sphere boundingSphere{};
    cyskalyr::NormalCone normalCone{};
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
    float geometricError = 0.0f;
};

struct BuiltMeshletSet {
    std::vector<BuiltCluster> clusters;
    std::vector<SubmeshRange> submeshes;
};

/// Splits a cleaned mesh into optimized clusters/meshlets with tight bounding spheres & normal cones.
[[nodiscard]] Result<BuiltMeshletSet> buildMeshlets(const CleanedMesh& cleaned,
                                                    const MeshletBuildSettings& settings = {});

/// Packs a list of `BuiltCluster`s into a GPU-ready `MeshletPageData` with quantized SoA streams.
/// If `outLocalToGlobal` is set, it receives the source vertex index of every page vertex.
[[nodiscard]] Result<MeshletPageData> packClustersIntoPage(
    const RawMesh& sourceMesh, const std::vector<BuiltCluster>& clusters,
    const std::vector<u32>& clusterIndices, const QuantizationConfig& quantization,
    MeshFlags meshFlags, u32 pageIndex, u32 pageFlags,
    std::vector<u32>* outLocalToGlobal = nullptr);

} // namespace cyprisme
