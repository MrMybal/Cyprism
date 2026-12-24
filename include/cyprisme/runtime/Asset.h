#pragma once

#include "cyprisme/core/Types.h"
#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Mat4.h>
#include <cyskalyr/linear/Quat.h>
#include <cyskalyr/linear/Vec2.h>
#include <cyskalyr/linear/Vec3.h>
#include <cyskalyr/linear/Vec4.h>
#include "cyprisme/quantize/Quantize.h"
#include "cyprisme/shared/GpuMeshlet.h"
#include "cyprisme/shared/GpuSkinning.h"
#include "cyprisme/shared/GpuVertex.h"

#include <array>
#include <span>
#include <cstdint>
#include <string>
#include <vector>

namespace cyprisme {

struct MaterialSlot {
    std::string name;
    SurfaceFlags flags = SurfaceFlags::DefaultOpaque;
    float alphaCutoff = 0.5f;
    u32 userTag = 0;
};

struct SubmeshRange {
    u32 materialIndex = 0;
    u32 firstMeshlet = 0;
    u32 meshletCount = 0;
    u32 firstTriangle = 0;
    u32 triangleCount = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
};

enum class StreamingPageFlags : u32 {
    None = 0u,
    RootPage = 1u << 0,
};

struct StreamingPageDesc {
    u32 pageIndex = 0;
    u32 flags = 0;
    u32 lodMin = 0;
    u32 lodMax = 0;
    u64 blobOffset = 0;
    u32 compressedSize = 0;
    u32 uncompressedSize = 0;
    u32 meshletCount = 0;
    u32 vertexCount = 0;
    u32 meshletVertexRefCount = 0;
    u32 meshletTriangleByteCount = 0;
    u64 pageHash64 = 0;

    [[nodiscard]] bool isRootPage() const noexcept {
        return (flags & static_cast<u32>(StreamingPageFlags::RootPage)) != 0u;
    }
};

/// Decoded in-memory streaming page containing GPU-ready SoA vertex streams and meshlet metadata.
struct MeshletPageData {
    u32 pageIndex = 0;
    u32 flags = 0;
    u32 lodMin = 0;
    u32 lodMax = 0;
    u32 vertexCount = 0;
    bool hasAttributes = false;
    bool hasExtraAttributes = false;
    bool hasSkinning = false;
    /// The file has shading attributes for this page, and they were left out (`skipShadingAttributes`).
    bool skippedAttributes = false;

    std::vector<gpu::GpuMeshlet> meshlets;
    std::vector<u32> meshletVertices;
    std::vector<u8> meshletTriangles;

    // Position stream (one of these is populated according to asset.quantization.positionMode).
    std::vector<gpu::GpuPositionFloat4> positionsFloat;
    std::vector<gpu::GpuPositionQuantized> positionsQ16;
    std::vector<gpu::GpuPositionQuantized21> positionsQ21;

    // Separated shading & skinning streams.
    std::vector<gpu::GpuVertexAttribQuantized> attributes;
    std::vector<gpu::GpuVertexAttribExtra> attributesExtra;
    std::vector<gpu::GpuSkinWeights> skinWeights;
    /// The fifth to eighth bones of each vertex, their weights part of the same sum of 65535.
    /// Empty when no vertex of the page follows more than 4.
    std::vector<gpu::GpuSkinWeights> skinWeightsMore;
};

struct SkeletonBone {
    std::string name;
    i32 parentIndex = -1;
    cyskalyr::Mat4 inverseBindMatrix = cyskalyr::Mat4::identity();
    cyskalyr::Mat4 bindLocalMatrix = cyskalyr::Mat4::identity();
};

struct SkeletalData {
    std::vector<SkeletonBone> bones;
    /// Per-meshlet skinning info (indexed globally across resident LOD0 meshlets or by meshlet).
    std::vector<gpu::GpuMeshletSkinInfo> meshletSkinInfos;
    /// Flat bone index list referenced by `GpuMeshletSkinInfo::boneListOffset/boneCount`.
    std::vector<u16> meshletBoneIndices;
};

struct MorphTargetDelta {
    u32 vertexIndex = 0;
    cyskalyr::Vec3 positionDelta{0.0f, 0.0f, 0.0f};
    cyskalyr::Vec3 normalDelta{0.0f, 0.0f, 0.0f};
};

struct MorphTargetData {
    std::string name;
    float defaultWeight = 0.0f;
    /// When `pageDeltaOffsets` is set: grouped by page, `vertexIndex` is the
    /// PAGE-LOCAL vertex index (the space of `decodePositions`), ascending within a page; vertices
    /// shared by several pages carry one delta per page. Otherwise (no page ranges) `vertexIndex` is
    /// an index into the cooked source mesh, which pages do not expose.
    std::vector<MorphTargetDelta> deltas;
    /// Deltas of page `p` are `deltas[pageDeltaOffsets[p], pageDeltaOffsets[p + 1])`
    /// (size `pageTable.size() + 1`, or empty without page ranges).
    std::vector<u32> pageDeltaOffsets;

    [[nodiscard]] std::span<const MorphTargetDelta> pageDeltas(u32 pageIndex) const noexcept {
        if (static_cast<std::size_t>(pageIndex) + 1u >= pageDeltaOffsets.size()) {
            return {};
        }
        const u32 b = pageDeltaOffsets[pageIndex];
        const u32 e = pageDeltaOffsets[pageIndex + 1u];
        if (b > e || e > deltas.size()) {
            return {};
        }
        return {deltas.data() + b, e - b};
    }
};

struct ProxyMeshData {
    std::vector<cyskalyr::Vec3> positions;
    std::vector<u32> indices;
    std::vector<u16> triangleMaterialIds;
    std::vector<SurfaceFlags> triangleFlags;
    /// Optional UV0 stream aligned with `positions` (populated for AlphaTested visibility proxies).
    std::vector<cyskalyr::Vec2> uv0;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};

    [[nodiscard]] bool empty() const noexcept {
        return positions.empty() || indices.empty();
    }
};

struct RtClusterGroupRange {
    u32 groupIndex = 0;
    u32 firstMeshlet = 0;
    u32 meshletCount = 0;
    u32 pageIndex = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
};

struct RtMetadata {
    u32 fallbackLodLevel = 0;
    u32 allowDynamicUpdate = 0;
    std::vector<RtClusterGroupRange> clusterGroups;
};

struct OmmEntryDesc {
    u32 subdivisionLevel = 0;
    u32 dataOffset = 0;
};

struct OmmSubmeshRange {
    u32 materialIndex = 0;
    u32 firstTriangle = 0;
    u32 triangleCount = 0;
};

/// Compacted Opacity Micromap (OMM) data for alpha-tested ray tracing geometry.
struct OmmData {
    u32 stateMode = 2; // 2 or 4
    std::vector<u8> micromapArray;
    std::vector<OmmEntryDesc> entries;
    std::vector<i32> triangleOmmIndices;
    std::vector<OmmSubmeshRange> submeshes;

    [[nodiscard]] bool empty() const noexcept {
        return triangleOmmIndices.empty();
    }
};

struct UserChunk {
    u32 fourCC = 0;
    std::vector<u8> payload;
};

/// Top-down traversal data for the Cluster DAG (optional `DagTraversal` section).
///
/// With it, `selectDagCut` only visits the groups whose projected error exceeds the threshold
/// (plus their children) instead of every DAG node. Layout contract (enforced by the reader):
/// - the children of group `g` (nodes whose `groupIndex == g`) are the contiguous range
///   `dagNodes[dagGroups[g].clusterStart, + clusterCount)`;
/// - root nodes (`groupIndex == kInvalidId`) are `dagNodes[rootNodeStart, dagNodes.size())`.
struct DagTraversalData {
    /// Per DAG node: group whose simplification produced it (kInvalidId for LOD 0 clusters).
    std::vector<u32> nodeCreatedByGroup;
    /// Per DAG group: sphere enclosing every meshlet bounding sphere reachable by opening the
    /// group (its children and, recursively, the groups that created them). Used to frustum cull
    /// whole subtrees.
    std::vector<cyskalyr::Sphere> groupCullSpheres;
    u32 rootNodeStart = 0;

    [[nodiscard]] bool empty() const noexcept {
        return nodeCreatedByGroup.empty();
    }
};

/// Whether a cluster belongs to the surface at level `lodLevel` (at most `maxLodLevel`): those of that
/// level, and the root clusters below it. A part that could not be simplified further (a small
/// submesh, a locked seam) has no coarser version: its clusters are roots, whatever their level, and
/// they are part of every coarser level. `node.lodLevel == lodLevel` alone leaves them out.
[[nodiscard]] inline bool isNodeAtLod(const gpu::GpuDagNode& node, u32 lodLevel) noexcept {
    return node.lodLevel == lodLevel || (node.lodLevel < lodLevel && node.groupIndex == kInvalidId);
}

/// Main in-memory container for a cooked or loaded `.cyprisme` asset.
struct CyprismeAsset {
    u16 formatMajor = 2;
    u16 formatMinor = 0;
    MeshFlags meshFlags = MeshFlags::None;
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
    cyskalyr::Sphere boundingSphere{};
    QuantizationConfig quantization{};
    u32 maxMeshletVertices = 64;
    u32 maxMeshletTriangles = 64;
    u32 maxLodLevel = 0;
    u64 contentHash64 = 0;

    std::vector<MaterialSlot> materials;
    std::vector<SubmeshRange> submeshes;
    std::vector<gpu::GpuClusterGroup> dagGroups;
    std::vector<gpu::GpuDagNode> dagNodes;
    DagTraversalData dagTraversal;
    std::vector<StreamingPageDesc> pageTable;
    std::vector<MeshletPageData> pages;

    SkeletalData skeletal;
    std::vector<MorphTargetData> morphTargets;
    RtMetadata rtMetadata;
    OmmData ommData;
    ProxyMeshData collisionProxy;
    ProxyMeshData visibilityProxy;
    std::vector<UserChunk> userChunks;

    /// Set by the reader when `ReadOptions` left out a section of the file (pages are not counted: see
    /// `pageTable` and `pages`). The writer refuses such an asset, whose file would lose the section; clear
    /// it to drop the section on purpose.
    bool hasSkippedSections = false;

    [[nodiscard]] cyskalyr::Vec3 decodePosition(const MeshletPageData& page, u32 vertexIndex) const noexcept;
    /// Batch version of `decodePosition` for vertices [0, out.size()) of `page` (bit-identical
    /// results, mode dispatch hoisted out of the loop). Missing vertices decode to zero.
    void decodePositions(const MeshletPageData& page, std::span<cyskalyr::Vec3> out) const noexcept;
    [[nodiscard]] cyskalyr::Vec3 decodeNormal(const MeshletPageData& page, u32 vertexIndex) const noexcept;
    [[nodiscard]] cyskalyr::Vec2 decodeUv0(const MeshletPageData& page, u32 vertexIndex) const noexcept;
    [[nodiscard]] const MeshletPageData* findResidentPage(u32 pageIndex) const noexcept;
    [[nodiscard]] const UserChunk* findUserChunk(u32 fourCC) const noexcept;
    [[nodiscard]] u64 totalResidentTriangles() const noexcept;
    [[nodiscard]] u64 totalResidentMeshlets() const noexcept;
    /// Returns the page table entry for `pageIndex` (O(1) when the table is dense, the cooker's layout).
    [[nodiscard]] const StreamingPageDesc* findPageDesc(u32 pageIndex) const noexcept;
};

/// Fills `out` (sized `pageTable.size()`) with a dense `pageIndex -> resident page` table
/// (nullptr when not resident).
/// O(pages); use it instead of repeated `findResidentPage` calls in per-frame loops.
/// Pointers are invalidated by any later insertion/removal in `asset.pages`.
void buildResidentPageLookup(const CyprismeAsset& asset,
                             std::vector<const MeshletPageData*>& out);

} // namespace cyprisme
