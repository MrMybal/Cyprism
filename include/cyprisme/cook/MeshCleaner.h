#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include "cyprisme/cook/CookJobs.h"
#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Mat4.h>
#include <cyskalyr/linear/Quat.h>
#include <cyskalyr/linear/Vec2.h>
#include <cyskalyr/linear/Vec3.h>
#include <cyskalyr/linear/Vec4.h>
#include "cyprisme/runtime/Asset.h"

#include <array>
#include <vector>

namespace cyprisme {

struct RawSubmesh {
    u32 materialIndex = 0;
    u32 firstIndex = 0;
    u32 indexCount = 0;
};

/// Uncooked source geometry input to the Cyprisme cooking pipeline.
struct RawMesh {
    std::vector<cyskalyr::Vec3> positions;
    std::vector<cyskalyr::Vec3> normals;
    std::vector<cyskalyr::Vec4> tangents;
    std::vector<cyskalyr::Vec2> uv0;
    std::vector<cyskalyr::Vec2> uv1;
    std::vector<cyskalyr::Vec4> colors;

    std::vector<std::array<u16, 4>> skinBoneIndices;
    std::vector<std::array<float, 4>> skinBoneWeights;
    /// The fifth to eighth bones of each vertex, the 8 weights summing to 1. Both empty when no
    /// vertex follows more than 4.
    std::vector<std::array<u16, 4>> skinBoneIndicesMore;
    std::vector<std::array<float, 4>> skinBoneWeightsMore;
    std::vector<SkeletonBone> skeleton;
    std::vector<MorphTargetData> morphTargets;

    std::vector<u32> indices;
    std::vector<MaterialSlot> materials;
    std::vector<RawSubmesh> submeshes;
    std::vector<UserChunk> userChunks;
};

struct CleanSettings {
    bool removeDegenerateTriangles = true;
    bool generateMissingNormals = true;
    bool generateMissingTangents = true;
    bool weldVertices = true;
    bool optimizeCacheAndFetch = true;
    /// When `optimizeCacheAndFetch` is set, also reorder triangles for post-transform vertex cache
    /// and overdraw. Useless when the mesh is clusterized afterwards (meshlet building reorders
    /// triangles), so `cookMesh` disables it; keep it for direct index-buffer rendering.
    bool optimizeTriangleOrder = true;
    /// What makes a triangle degenerate is its shape, not its size: with L its longest edge and h the
    /// height above it, it is dropped when (h / L)^2 is not above this (h / L <= 1e-6: three points on
    /// a line, to the rounding of a float). The same on a building and on a screw.
    float degenerateRelativeEpsilon = 1e-12f;
    /// Optional absolute threshold: triangles whose |cross(e1, e2)|^2 (twice the area, squared: cm^4)
    /// is not above this are dropped too. 0 drops only triangles without area.
    float degenerateAreaEpsilon = 0.0f;
    /// Workers for vertex stream remapping (0 = every lane of `jobs`, or the hardware concurrency).
    /// Output is bit-identical for any value.
    u32 workerThreadCount = 0;
    /// Runs the parallel loops (see ICookJobs). Null: a CookThreadPool created for this call when
    /// more than one worker is wanted. The host's own jobs mean Cyprisme creates no thread.
    ICookJobs* jobs = nullptr;
    /// For the normals generated when the mesh has none: an edge whose two triangles make a larger angle
    /// than this (between their normals) is sharp, and its vertices are split. 60 degrees by default: a
    /// cube has flat faces, a cylinder a smooth side. 0: every face is flat. Pi: every edge is smooth, and
    /// no vertex is added.
    float normalCreaseAngleRadians = 1.04719755f;
};

struct CleanStats {
    u32 inputVertices = 0;
    u32 outputVertices = 0;
    u32 inputTriangles = 0;
    u32 outputTriangles = 0;
    u32 removedInvalidTriangles = 0;
    u32 removedDegenerateTriangles = 0;
    bool generatedNormals = false;
    bool generatedTangents = false;
};

struct CleanedMesh {
    RawMesh mesh;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
    cyskalyr::Sphere boundingSphere{};
    CleanStats stats{};
};

/// Validates, cleans, welds, computes missing normals/tangents, and optimizes a raw mesh deterministically.
[[nodiscard]] Result<CleanedMesh> cleanMesh(const RawMesh& input,
                                            const CleanSettings& settings = {});

} // namespace cyprisme
