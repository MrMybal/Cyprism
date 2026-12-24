#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "cyprisme/runtime/Asset.h"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace cyprisme {

inline constexpr std::uint8_t kCyprismeMagic[8] = {'C', 'Y', 'P', 'R', 'I', 'S', 'M', 'E'};
inline constexpr std::uint32_t kCyprismeHeaderSize = 64;

enum class SectionType : u32 {
    MeshHeader = 1,
    MaterialsAndSurfaceFlags = 2,
    DagHierarchy = 3,
    StreamingPageTable = 4,
    StreamingPagesBlob = 5,
    SkeletalData = 6,
    MorphTargets = 7,
    RtMetadata = 8,
    CollisionProxy = 9,
    VisibilityProxy = 10,
    UserChunks = 11,
    OpacityMicromaps = 12,
    /// Optional: top-down DAG traversal data (`DagTraversalData`).
    DagTraversal = 13,
    /// Optional: per-page ranges of page-local morph target deltas.
    MorphTargetPageRanges = 14,
};

struct SectionDirectoryEntry {
    SectionType type = SectionType::MeshHeader;
    u32 flags = 0;
    u64 offset = 0;
    u64 size = 0;
};

struct FileHeaderInfo {
    u16 formatMajor = 0;
    u16 formatMinor = 0;
    MeshFlags meshFlags = MeshFlags::None;
    u64 contentHash64 = 0;
    u64 totalFileSize = 0;
    std::vector<SectionDirectoryEntry> sections;
};

struct ReadOptions {
    /// Compares the content with the hash of the header. From a file, only when every page is read: see
    /// `readCyprismeFromFile`. The pages that are read are always checked with their own hash.
    bool verifyContentHash = true;
    bool loadAllPages = true;
    bool loadRootPageOnly = false;
    bool loadProxiesOnly = false;
    bool loadSkeletal = true;
    bool loadMorphTargets = true;
    bool loadRtMetadata = true;
    bool loadUserChunks = true;
    /// If true, skips decompressing shading attributes/extra streams (Position-Only fast path).
    bool skipShadingAttributes = false;
};

/// Reads and validates only the 64-byte file header and section directory.
[[nodiscard]] Result<FileHeaderInfo> inspectCyprismeHeader(ByteSpan bytes);

/// Reads a `.cyprisme` asset from an in-memory buffer with selective section/page loading.
[[nodiscard]] Result<CyprismeAsset> readCyprismeFromMemory(ByteSpan bytes,
                                                           const ReadOptions& options = {});

/// Reads a `.cyprisme` asset from disk with selective section/page loading. Without every page (root page,
/// proxies, no page) or without `verifyContentHash`, only the header, the sections and the pages asked for
/// are read, not the rest of the file: its content hash is not verified then.
[[nodiscard]] Result<CyprismeAsset> readCyprismeFromFile(std::string_view filePath,
                                                         const ReadOptions& options = {});

/// Stream sizes of one page blob, read from its header only (no decoding, no allocation).
struct PageBlobLayout {
    u32 pageIndex = 0;
    u32 flags = 0;
    u32 lodMin = 0;
    u32 lodMax = 0;
    u32 vertexCount = 0;
    u32 meshletCount = 0;
    /// Number of `u32` entries in the meshlet vertex reference stream.
    u32 meshletVertexCount = 0;
    /// Number of bytes in the meshlet local triangle stream.
    u32 meshletTriangleByteCount = 0;
    PositionQuantizationMode positionMode = PositionQuantizationMode::Unorm16;
    bool hasAttributes = false;
    bool hasExtraAttributes = false;
    bool hasSkinning = false;
    bool hasMoreBones = false; ///< a stream of the bones after the fourth.
};

/// Caller-owned decode destinations, e.g. persistently mapped GPU upload memory, so a streamed
/// page is decoded exactly once with no intermediate allocation or copy. Each non-empty span must
/// hold at least the count reported by `PageBlobLayout`; an empty span skips that stream.
/// `positions` receives `vertexCount` elements of the page position format (GpuPositionFloat4,
/// GpuPositionQuantized or GpuPositionQuantized21), as raw bytes.
struct PageDecodeTargets {
    std::span<gpu::GpuMeshlet> meshlets;
    std::span<u32> meshletVertices;
    std::span<u8> meshletTriangles;
    MutableByteSpan positions;
    std::span<gpu::GpuVertexAttribQuantized> attributes;
    std::span<gpu::GpuVertexAttribExtra> attributesExtra;
    std::span<gpu::GpuSkinWeights> skinWeights;
    std::span<gpu::GpuSkinWeights> skinWeightsMore; ///< MeshletPageData::skinWeightsMore.
};

/// Reads a page blob header to size `PageDecodeTargets` (no hash check, no decoding).
[[nodiscard]] Result<PageBlobLayout> inspectCyprismePageBlob(ByteSpan compressedPageBytes);

/// Zero-allocation page decode into caller-owned memory. Validates the page hash, the header
/// against `desc`, and every meshlet slice against the decoded stream sizes.
[[nodiscard]] Status decodeCyprismePageBlobInto(ByteSpan compressedPageBytes,
                                                const StreamingPageDesc& desc,
                                                PositionQuantizationMode expectedPosMode,
                                                const PageDecodeTargets& targets);

/// Decodes a single streaming page from its raw compressed page blob bytes (useful for custom async I/O backends).
[[nodiscard]] Result<MeshletPageData> decodeCyprismePageBlob(
    ByteSpan compressedPageBytes, const StreamingPageDesc& desc,
    PositionQuantizationMode expectedPosMode, bool skipShadingAttributes = false);

/// Decodes a single streaming page on demand from an in-memory `.cyprisme` buffer.
[[nodiscard]] Result<MeshletPageData> readCyprismePageFromMemory(
    ByteSpan fileBytes, const CyprismeAsset& asset, u32 pageIndex,
    bool skipShadingAttributes = false);

/// Decodes a single streaming page on demand from disk without reading other pages.
[[nodiscard]] Result<MeshletPageData> readCyprismePageFromFile(
    std::string_view filePath, const CyprismeAsset& asset, u32 pageIndex,
    bool skipShadingAttributes = false);

} // namespace cyprisme
