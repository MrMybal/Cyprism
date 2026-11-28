#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "cyprisme/runtime/Asset.h"

#include <cstdint>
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

/// Reads a `.cyprisme` asset from disk with selective section/page loading.
[[nodiscard]] Result<CyprismeAsset> readCyprismeFromFile(std::string_view filePath,
                                                         const ReadOptions& options = {});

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
