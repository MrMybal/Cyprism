#include "detail/Trace.h"
#include "cyprisme/runtime/Reader.h"
#include "cyprisme/core/Hash.h"
#include "cyprisme/core/Version.h"
#include "detail/BinaryCodec.h"
#include "detail/FileHead.h"
#include "detail/FilePath.h"
#include "detail/MeshoptApi.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <string>

namespace cyprisme {
namespace {

inline constexpr std::size_t kDirectoryEntrySize = 24;

/// True when [offset, offset + size) lies inside [0, limit) without u64 wrap-around.
[[nodiscard]] constexpr bool rangeFits(u64 offset, u64 size, u64 limit) noexcept {
    return offset <= limit && size <= limit - offset;
}

/// A count read from the file, before anything is sized by it. Every element takes at
/// least one byte of its section, so a count above the bytes left belongs to a damaged file. The
/// arrays were sized first and the bytes checked while reading: twelve bytes of file could ask
/// for several gigabytes (4 billion elements) before the first read failed.
[[nodiscard]] bool countFits(const detail::ByteReader& r, u64 count) noexcept {
    return count <= r.remaining();
}

/// Parses and validates the optional DagTraversal section against the already-loaded DAG, so the
/// runtime traversal can trust its ranges (O(nodes + groups)).
[[nodiscard]] Status readDagTraversal(ByteSpan section, CyprismeAsset& asset) {
    detail::ByteReader r(section);
    u32 nodeCount = 0;
    u32 groupCount = 0;
    u32 rootStart = 0;
    if (!r.readU32(nodeCount) || !r.readU32(groupCount) || !r.readU32(rootStart)) {
        return Status::error(StatusCode::CorruptData, "Truncated DagTraversal header");
    }
    if (nodeCount != asset.dagNodes.size() || groupCount != asset.dagGroups.size() ||
        rootStart > nodeCount) {
        return Status::error(StatusCode::CorruptData, "DagTraversal does not match DagHierarchy");
    }
    DagTraversalData t{};
    t.rootNodeStart = rootStart;
    t.nodeCreatedByGroup.resize(nodeCount);
    for (u32 i = 0; i < nodeCount; ++i) {
        if (!r.readU32(t.nodeCreatedByGroup[i])) {
            return Status::error(StatusCode::CorruptData, "Truncated DagTraversal nodes");
        }
        const u32 g = t.nodeCreatedByGroup[i];
        if (g != kInvalidId && g >= groupCount) {
            return Status::error(StatusCode::CorruptData, "DagTraversal group out of range");
        }
    }
    t.groupCullSpheres.resize(groupCount);
    for (u32 g = 0; g < groupCount; ++g) {
        if (!r.readSphere(t.groupCullSpheres[g])) {
            return Status::error(StatusCode::CorruptData, "Truncated DagTraversal spheres");
        }
    }
    // Layout contract: group children ranges and the root range partition the node array.
    for (u32 g = 0; g < groupCount; ++g) {
        const auto& grp = asset.dagGroups[g];
        if (!rangeFits(grp.clusterStart, grp.clusterCount, rootStart)) {
            return Status::error(StatusCode::CorruptData, "DagTraversal group range invalid");
        }
        for (u32 n = grp.clusterStart; n < grp.clusterStart + grp.clusterCount; ++n) {
            if (asset.dagNodes[n].groupIndex != g) {
                return Status::error(StatusCode::CorruptData, "DagTraversal child mismatch");
            }
        }
    }
    for (u32 n = rootStart; n < nodeCount; ++n) {
        if (asset.dagNodes[n].groupIndex != kInvalidId) {
            return Status::error(StatusCode::CorruptData, "DagTraversal root mismatch");
        }
    }
    asset.dagTraversal = std::move(t);
    return Status::ok();
}

/// Parses the optional MorphTargetPageRanges section and validates it against the page table, so
/// page-local deltas can be applied without per-delta bounds surprises.
[[nodiscard]] Status readMorphPageRanges(ByteSpan section, CyprismeAsset& asset) {
    detail::ByteReader r(section);
    u32 targetCount = 0;
    if (!r.readU32(targetCount) || targetCount != asset.morphTargets.size()) {
        return Status::error(StatusCode::CorruptData, "MorphTargetPageRanges count mismatch");
    }
    for (auto& mt : asset.morphTargets) {
        u32 n = 0;
        if (!r.readU32(n) || (n != 0u && n != asset.pageTable.size() + 1u)) {
            return Status::error(StatusCode::CorruptData, "MorphTargetPageRanges size mismatch");
        }
        mt.pageDeltaOffsets.resize(n);
        for (u32 i = 0; i < n; ++i) {
            if (!r.readU32(mt.pageDeltaOffsets[i]) ||
                (i > 0u && mt.pageDeltaOffsets[i] < mt.pageDeltaOffsets[i - 1u])) {
                return Status::error(StatusCode::CorruptData, "Invalid morph page range");
            }
        }
        if (n == 0u) {
            continue;
        }
        if (mt.pageDeltaOffsets.front() != 0u || mt.pageDeltaOffsets.back() != mt.deltas.size()) {
            return Status::error(StatusCode::CorruptData, "Morph page ranges do not cover deltas");
        }
        for (std::size_t p = 0; p + 1u < n; ++p) {
            const u32 vc = asset.pageTable[p].vertexCount;
            for (u32 d = mt.pageDeltaOffsets[p]; d < mt.pageDeltaOffsets[p + 1u]; ++d) {
                if (mt.deltas[d].vertexIndex >= vc) {
                    return Status::error(StatusCode::CorruptData, "Morph delta vertex out of page");
                }
            }
        }
    }
    return Status::ok();
}

/// Whether `options` ask for the sections of this type. The pages are a matter of their own (always true).
[[nodiscard]] constexpr bool isSectionRead(SectionType type, const ReadOptions& options) noexcept {
    switch (type) {
    case SectionType::MeshHeader:
    case SectionType::MaterialsAndSurfaceFlags:
    case SectionType::StreamingPageTable:
    case SectionType::StreamingPagesBlob:
    case SectionType::CollisionProxy:
    case SectionType::VisibilityProxy:
        return true;
    case SectionType::DagHierarchy:
    case SectionType::DagTraversal:
        return !options.loadProxiesOnly;
    case SectionType::SkeletalData:
        return !options.loadProxiesOnly && options.loadSkeletal;
    case SectionType::MorphTargets:
    case SectionType::MorphTargetPageRanges:
        return !options.loadProxiesOnly && options.loadMorphTargets;
    case SectionType::RtMetadata:
    case SectionType::OpacityMicromaps:
        return !options.loadProxiesOnly && options.loadRtMetadata;
    case SectionType::UserChunks:
        return options.loadUserChunks;
    }
    return false; // of a later 2.x format
}

[[nodiscard]] const SectionDirectoryEntry* findSection(
    const std::vector<SectionDirectoryEntry>& sections, SectionType type) noexcept {
    for (const auto& s : sections) {
        if (s.type == type) {
            return &s;
        }
    }
    return nullptr;
}

[[nodiscard]] Status readProxyMesh(ByteSpan span, ProxyMeshData& out) {
    detail::ByteReader r(span);
    u32 vertexCount = 0;
    u32 indexCount = 0;
    u32 hasUv0 = 0;
    if (!r.readU32(vertexCount) || !r.readU32(indexCount) || !r.readU32(hasUv0) ||
        !r.readAabb(out.localAabb)) {
        return Status::error(StatusCode::CorruptData, "Truncated proxy header");
    }
    const u32 triCount = indexCount / 3u;
    if (!countFits(r, vertexCount)) {
        return Status::error(StatusCode::CorruptData, "Count larger than its section");
    }
    out.positions.resize(vertexCount);
    for (u32 i = 0; i < vertexCount; ++i) {
        if (!r.readVec3(out.positions[i])) {
            return Status::error(StatusCode::CorruptData, "Truncated proxy positions");
        }
    }
    if (!countFits(r, indexCount)) {
        return Status::error(StatusCode::CorruptData, "Count larger than its section");
    }
    out.indices.resize(indexCount);
    for (u32 i = 0; i < indexCount; ++i) {
        if (!r.readU32(out.indices[i])) {
            return Status::error(StatusCode::CorruptData, "Truncated proxy indices");
        }
    }
    if (!countFits(r, triCount)) {
        return Status::error(StatusCode::CorruptData, "Count larger than its section");
    }
    out.triangleMaterialIds.resize(triCount);
    for (u32 i = 0; i < triCount; ++i) {
        if (!r.readU16(out.triangleMaterialIds[i])) {
            return Status::error(StatusCode::CorruptData, "Truncated proxy triangleMaterialIds");
        }
    }
    if (!countFits(r, triCount)) {
        return Status::error(StatusCode::CorruptData, "Count larger than its section");
    }
    out.triangleFlags.resize(triCount);
    for (u32 i = 0; i < triCount; ++i) {
        u32 fl = 0;
        if (!r.readU32(fl)) {
            return Status::error(StatusCode::CorruptData, "Truncated proxy triangleFlags");
        }
        out.triangleFlags[i] = static_cast<SurfaceFlags>(fl);
    }
    out.uv0.clear();
    if (hasUv0 != 0u) {
        if (!countFits(r, vertexCount)) {
            return Status::error(StatusCode::CorruptData, "Count larger than its section");
        }
        out.uv0.resize(vertexCount);
        for (u32 i = 0; i < vertexCount; ++i) {
            if (!r.readVec2(out.uv0[i])) {
                return Status::error(StatusCode::CorruptData, "Truncated proxy uv0");
            }
        }
    }
    return Status::ok();
}

[[nodiscard]] constexpr bool hostIsLittleEndian() noexcept {
    return std::endian::native == std::endian::little;
}

/// Page header plus the byte ranges of every encoded stream (no decoding, no allocation).
struct ParsedPageBlob {
    PageBlobLayout layout{};
    ByteSpan meshletBytes;
    ByteSpan positions;
    ByteSpan attributes;
    ByteSpan extraAttributes;
    ByteSpan skinWeights;
    ByteSpan skinWeightsMore;
    ByteSpan meshletVertices;
    ByteSpan meshletTriangles;
};

[[nodiscard]] Status parsePageBlob(ByteSpan blob, ParsedPageBlob& out) {
    detail::ByteReader r(blob);
    auto& L = out.layout;
    u8 streamMask = 0;
    u8 posModeRaw = 0;
    u16 reserved = 0;
    u32 posEncSize = 0;
    u32 attrEncSize = 0;
    u32 extraEncSize = 0;
    u32 skinEncSize = 0;
    u32 mVertEncSize = 0;
    u32 mTriSize = 0;

    if (!r.readU32(L.pageIndex) || !r.readU32(L.flags) || !r.readU32(L.lodMin) ||
        !r.readU32(L.lodMax) || !r.readU32(L.vertexCount) || !r.readU32(L.meshletCount) ||
        !r.readU32(L.meshletVertexCount) || !r.readU32(L.meshletTriangleByteCount) ||
        !r.readU8(streamMask) || !r.readU8(posModeRaw) || !r.readU16(reserved) ||
        !r.readU32(posEncSize) || !r.readU32(attrEncSize) || !r.readU32(extraEncSize) ||
        !r.readU32(skinEncSize) || !r.readU32(mVertEncSize) || !r.readU32(mTriSize)) {
        return Status::error(StatusCode::CorruptData, "Truncated page header");
    }
    L.positionMode = static_cast<PositionQuantizationMode>(posModeRaw);
    L.hasAttributes = (streamMask & 1u) != 0u;
    L.hasExtraAttributes = (streamMask & 2u) != 0u;
    L.hasSkinning = (streamMask & 4u) != 0u;
    L.hasMoreBones = L.hasSkinning && (streamMask & 8u) != 0u;

    const u64 meshletBytes = static_cast<u64>(L.meshletCount) * sizeof(gpu::GpuMeshlet);
    if (meshletBytes > r.remaining() ||
        !r.readSpan(static_cast<std::size_t>(meshletBytes), out.meshletBytes)) {
        return Status::error(StatusCode::CorruptData, "Truncated page meshlets");
    }
    // The vertex streams are compressed, their decoded size is not in the blob. A
    // triangle names its vertices by a byte: a meshlet addresses 256 vertices at most, and the
    // vertices of a page are those its meshlets use. Counts above that are not a page; they
    // used to size the decode targets (48 GB of positions for a count of 4 billion).
    const u64 addressable = static_cast<u64>(L.meshletCount) * 256u;
    if (L.meshletVertexCount > addressable || L.vertexCount > addressable) {
        return Status::error(StatusCode::CorruptData, "Page counts exceed what its meshlets address");
    }
    if (!r.readSpan(posEncSize, out.positions)) {
        return Status::error(StatusCode::CorruptData, "Truncated position stream");
    }
    if (!r.readSpan(attrEncSize, out.attributes)) {
        return Status::error(StatusCode::CorruptData, "Truncated attribute stream");
    }
    if (!r.readSpan(extraEncSize, out.extraAttributes)) {
        return Status::error(StatusCode::CorruptData, "Truncated extra attribute stream");
    }
    if (!r.readSpan(skinEncSize, out.skinWeights)) {
        return Status::error(StatusCode::CorruptData, "Truncated skin stream");
    }
    if (!r.readSpan(mVertEncSize, out.meshletVertices)) {
        return Status::error(StatusCode::CorruptData, "Truncated meshlet vertex refs");
    }
    if (!r.readSpan(mTriSize, out.meshletTriangles) || mTriSize != L.meshletTriangleByteCount) {
        return Status::error(StatusCode::CorruptData, "Truncated meshlet triangles");
    }
    u32 moreEncSize = 0;
    if (L.hasMoreBones && (!r.readU32(moreEncSize) || !r.readSpan(moreEncSize, out.skinWeightsMore))) {
        return Status::error(StatusCode::CorruptData, "Truncated stream of the bones after the fourth");
    }
    return Status::ok();
}

[[nodiscard]] std::size_t positionStride(PositionQuantizationMode mode) noexcept {
    switch (mode) {
    case PositionQuantizationMode::Float32:
        return sizeof(gpu::GpuPositionFloat4);
    case PositionQuantizationMode::Unorm16:
        return sizeof(gpu::GpuPositionQuantized);
    case PositionQuantizationMode::Unorm21:
        return sizeof(gpu::GpuPositionQuantized21);
    }
    return 0;
}

/// Validates the hash and header/descriptor consistency, then parses the stream ranges.
[[nodiscard]] Status preparePageBlob(ByteSpan blob, const StreamingPageDesc& desc,
                                     PositionQuantizationMode expectedPosMode,
                                     ParsedPageBlob& parsed) {
    if (desc.pageHash64 != 0u) {
        const u64 computed = hash64(blob);
        if (computed != desc.pageHash64) {
            return Status::error(StatusCode::ChecksumMismatch, "Streaming page hash mismatch");
        }
    }
    if (Status st = parsePageBlob(blob, parsed); !st) {
        return st;
    }
    if (parsed.layout.positionMode != expectedPosMode) {
        return Status::error(StatusCode::CorruptData, "Page position quantization mode mismatch");
    }
    if (parsed.layout.pageIndex != desc.pageIndex) {
        return Status::error(StatusCode::CorruptData,
                             "Page header index does not match its descriptor");
    }
    return Status::ok();
}

template <typename Elem>
[[nodiscard]] Status decodeVertexStream(std::span<Elem> target, ByteSpan src, bool present,
                                        u32 vertexCount, const char* what) {
    if (target.empty() || !present || vertexCount == 0u) {
        return Status::ok();
    }
    if (target.size() < vertexCount) {
        return Status::error(StatusCode::InvalidArgument, what);
    }
    if (meshopt_decodeVertexBuffer(target.data(), vertexCount, sizeof(Elem), src.data(),
                                   src.size()) != 0) {
        return Status::error(StatusCode::CorruptData, what);
    }
    return Status::ok();
}

/// Decodes every requested stream of `parsed` into caller-owned memory. Empty targets are skipped.
[[nodiscard]] Status decodeParsedPage(const ParsedPageBlob& parsed, const PageDecodeTargets& t) {
    const auto& L = parsed.layout;

    if (!t.meshlets.empty()) {
        if (t.meshlets.size() < L.meshletCount) {
            return Status::error(StatusCode::InvalidArgument, "Meshlet target too small");
        }
        if constexpr (hostIsLittleEndian()) {
            // The on-disk meshlet record is the little-endian image of `GpuMeshlet` (64 bytes).
            if (L.meshletCount > 0u) {
                std::memcpy(t.meshlets.data(), parsed.meshletBytes.data(),
                            parsed.meshletBytes.size());
            }
        } else {
            detail::ByteReader mr(parsed.meshletBytes);
            for (u32 i = 0; i < L.meshletCount; ++i) {
                if (!mr.readGpuMeshlet(t.meshlets[i])) {
                    return Status::error(StatusCode::CorruptData, "Truncated page meshlets");
                }
            }
        }
        // Bounds-check meshlet slices once here so consumers can index them without checks.
        for (u32 i = 0; i < L.meshletCount; ++i) {
            const auto& m = t.meshlets[i];
            if (static_cast<u64>(m.vertexOffset) + m.vertexCount > L.meshletVertexCount ||
                static_cast<u64>(m.triangleOffset) + static_cast<u64>(m.triangleCount) * 3u >
                    L.meshletTriangleByteCount) {
                return Status::error(StatusCode::CorruptData, "Meshlet slice out of bounds");
            }
        }
    }

    if (!t.positions.empty() && L.vertexCount > 0u) {
        const std::size_t stride = positionStride(L.positionMode);
        if (stride == 0u || t.positions.size() < static_cast<u64>(L.vertexCount) * stride) {
            return Status::error(StatusCode::InvalidArgument, "Position target too small");
        }
        if (meshopt_decodeVertexBuffer(t.positions.data(), L.vertexCount, stride,
                                       parsed.positions.data(), parsed.positions.size()) != 0) {
            return Status::error(StatusCode::CorruptData, "Failed to decode position vertex stream");
        }
    }

    if (Status st = decodeVertexStream(t.attributes, parsed.attributes, L.hasAttributes,
                                       L.vertexCount, "Failed to decode attribute stream");
        !st) {
        return st;
    }
    if (Status st = decodeVertexStream(t.attributesExtra, parsed.extraAttributes,
                                       L.hasExtraAttributes, L.vertexCount,
                                       "Failed to decode extra attribute stream");
        !st) {
        return st;
    }
    if (Status st = decodeVertexStream(t.skinWeights, parsed.skinWeights, L.hasSkinning,
                                       L.vertexCount, "Failed to decode skin stream");
        !st) {
        return st;
    }
    if (Status st = decodeVertexStream(t.skinWeightsMore, parsed.skinWeightsMore, L.hasMoreBones,
                                       L.vertexCount, "Failed to decode the bones after the fourth");
        !st) {
        return st;
    }

    if (!t.meshletVertices.empty() && L.meshletVertexCount > 0u) {
        if (t.meshletVertices.size() < L.meshletVertexCount) {
            return Status::error(StatusCode::InvalidArgument, "Meshlet vertex target too small");
        }
        if (meshopt_decodeIndexSequence(t.meshletVertices.data(), L.meshletVertexCount,
                                        sizeof(u32), parsed.meshletVertices.data(),
                                        parsed.meshletVertices.size()) != 0) {
            return Status::error(StatusCode::CorruptData, "Failed to decode meshlet vertex refs");
        }
    }

    if (!t.meshletTriangles.empty() && L.meshletTriangleByteCount > 0u) {
        if (t.meshletTriangles.size() < L.meshletTriangleByteCount) {
            return Status::error(StatusCode::InvalidArgument, "Meshlet triangle target too small");
        }
        std::memcpy(t.meshletTriangles.data(), parsed.meshletTriangles.data(),
                    L.meshletTriangleByteCount);
    }

    // The indices themselves. The slices of the meshlets are checked above; what they
    // hold was not: a vertex reference past the vertices of the page, or a triangle corner past
    // the vertices of its meshlet, sent every consumer (the CPU extraction, the BLAS builds, the
    // GPU) reading outside the page. One pass over bytes already in the cache.
    if (!t.meshletVertices.empty()) {
        for (u32 i = 0; i < L.meshletVertexCount; ++i) {
            if (t.meshletVertices[i] >= L.vertexCount) {
                return Status::error(StatusCode::CorruptData, "Meshlet vertex reference out of bounds");
            }
        }
    }
    if (!t.meshlets.empty() && !t.meshletTriangles.empty()) {
        for (u32 i = 0; i < L.meshletCount; ++i) {
            const auto& m = t.meshlets[i];
            const u8* corners = t.meshletTriangles.data() + m.triangleOffset;
            const u32 cornerCount = static_cast<u32>(m.triangleCount) * 3u;
            for (u32 c = 0; c < cornerCount; ++c) {
                if (corners[c] >= m.vertexCount) {
                    return Status::error(StatusCode::CorruptData, "Meshlet triangle corner out of bounds");
                }
            }
        }
    }
    return Status::ok();
}

template <typename T>
[[nodiscard]] MutableByteSpan asBytes(std::vector<T>& v) noexcept {
    return {reinterpret_cast<u8*>(v.data()), v.size() * sizeof(T)};
}

[[nodiscard]] Result<MeshletPageData> decodePageBlob(ByteSpan blob,
                                                     const StreamingPageDesc& desc,
                                                     PositionQuantizationMode expectedPosMode,
                                                     bool skipShadingAttributes) {
    ParsedPageBlob parsed{};
    if (Status st = preparePageBlob(blob, desc, expectedPosMode, parsed); !st) {
        return st;
    }
    const auto& L = parsed.layout;

    MeshletPageData page{};
    page.pageIndex = L.pageIndex;
    page.flags = L.flags;
    page.lodMin = L.lodMin;
    page.lodMax = L.lodMax;
    page.vertexCount = L.vertexCount;
    page.hasAttributes = L.hasAttributes && !skipShadingAttributes;
    page.hasExtraAttributes = L.hasExtraAttributes && !skipShadingAttributes;
    page.hasSkinning = L.hasSkinning;
    page.skippedAttributes = skipShadingAttributes && (L.hasAttributes || L.hasExtraAttributes);

    PageDecodeTargets targets{};
    page.meshlets.resize(L.meshletCount);
    targets.meshlets = page.meshlets;
    if (L.vertexCount > 0u) {
        switch (L.positionMode) {
        case PositionQuantizationMode::Float32:
            page.positionsFloat.resize(L.vertexCount);
            targets.positions = asBytes(page.positionsFloat);
            break;
        case PositionQuantizationMode::Unorm16:
            page.positionsQ16.resize(L.vertexCount);
            targets.positions = asBytes(page.positionsQ16);
            break;
        case PositionQuantizationMode::Unorm21:
            page.positionsQ21.resize(L.vertexCount);
            targets.positions = asBytes(page.positionsQ21);
            break;
        }
        if (page.hasAttributes) {
            page.attributes.resize(L.vertexCount);
            targets.attributes = page.attributes;
        }
        if (page.hasExtraAttributes) {
            page.attributesExtra.resize(L.vertexCount);
            targets.attributesExtra = page.attributesExtra;
        }
        if (page.hasSkinning) {
            page.skinWeights.resize(L.vertexCount);
            targets.skinWeights = page.skinWeights;
            if (L.hasMoreBones) {
                page.skinWeightsMore.resize(L.vertexCount);
                targets.skinWeightsMore = page.skinWeightsMore;
            }
        }
    }
    page.meshletVertices.resize(L.meshletVertexCount);
    targets.meshletVertices = page.meshletVertices;
    page.meshletTriangles.resize(L.meshletTriangleByteCount);
    targets.meshletTriangles = page.meshletTriangles;

    if (Status st = decodeParsedPage(parsed, targets); !st) {
        return st;
    }
    return page;
}

[[nodiscard]] Result<std::vector<u8>> loadFileBytes(std::string_view filePath) {
    std::ifstream file(detail::utf8Path(filePath), std::ios::binary | std::ios::ate); // UTF-8 name: see utf8Path()
    if (!file) {
        return Result<std::vector<u8>>::error(StatusCode::IoError, "Failed to open file");
    }
    const auto endPos = file.tellg();
    if (endPos < 0) {
        return Result<std::vector<u8>>::error(StatusCode::IoError, "Failed to query file size");
    }
    const auto size = static_cast<std::size_t>(endPos);
    file.seekg(0, std::ios::beg);
    std::vector<u8> bytes(size);
    if (size > 0 && !file.read(reinterpret_cast<char*>(bytes.data()),
                               static_cast<std::streamsize>(size))) {
        return Result<std::vector<u8>>::error(StatusCode::IoError, "Failed to read file");
    }
    return bytes;
}

/// Where the section directory of a file is.
struct DirectoryRange {
    u64 offset = 0;
    std::size_t size = 0;
};

/// Checks the 64-byte header of a file of `available` bytes. The directory is inside the file.
[[nodiscard]] Status parseHeader(ByteSpan head, u64 available, FileHeaderInfo& info, DirectoryRange& directory) {
    if (head.size() < kCyprismeHeaderSize || available < kCyprismeHeaderSize) {
        return Status::error(StatusCode::CorruptData, "Buffer smaller than 64-byte Cyprisme header");
    }
    if (std::memcmp(head.data(), kCyprismeMagic, sizeof(kCyprismeMagic)) != 0) {
        return Status::error(StatusCode::CorruptData, "Invalid Cyprisme magic");
    }

    detail::ByteReader r(head);
    u32 rawFlags = 0;
    u32 sectionCount = 0;
    u32 dirOffset = 0;
    if (!r.skip(8) || !r.readU16(info.formatMajor) || !r.readU16(info.formatMinor) || !r.readU32(rawFlags) ||
        !r.readU64(info.contentHash64) || !r.readU32(sectionCount) || !r.readU32(dirOffset) ||
        !r.readU64(info.totalFileSize)) {
        return Status::error(StatusCode::CorruptData, "Truncated Cyprisme header");
    }

    if (info.formatMajor != CYPRISME_FORMAT_VERSION_MAJOR) {
        std::string message = "Unsupported Cyprisme format " + std::to_string(info.formatMajor) + "." +
                              std::to_string(info.formatMinor) + " (this reader reads " +
                              std::to_string(CYPRISME_FORMAT_VERSION_MAJOR) + ".x)";
        if (info.formatMajor < 2u) {
            message += ": format 1.x stores metres with +Y up; re-cook the asset from its source "
                       "(format 2.0 is centimetres, +Z up)";
        }
        return Status::error(StatusCode::UnsupportedVersion, std::move(message));
    }
    if (info.totalFileSize < kCyprismeHeaderSize || info.totalFileSize > available) {
        return Status::error(StatusCode::CorruptData, "Buffer smaller than declared totalFileSize");
    }

    info.meshFlags = static_cast<MeshFlags>(rawFlags);
    const u64 dirBytes = static_cast<u64>(sectionCount) * kDirectoryEntrySize;
    if (!rangeFits(dirOffset, dirBytes, available)) {
        return Status::error(StatusCode::CorruptData, "Section directory out of bounds");
    }
    directory = {dirOffset, static_cast<std::size_t>(dirBytes)};
    return Status::ok();
}

/// Reads the section directory: every section is inside the file.
[[nodiscard]] Status parseDirectory(ByteSpan directory, FileHeaderInfo& info) {
    detail::ByteReader dr(directory);
    info.sections.resize(directory.size() / kDirectoryEntrySize);
    for (auto& section : info.sections) {
        u32 typeRaw = 0;
        if (!dr.readU32(typeRaw) || !dr.readU32(section.flags) || !dr.readU64(section.offset) ||
            !dr.readU64(section.size)) {
            return Status::error(StatusCode::CorruptData, "Truncated section directory entry");
        }
        section.type = static_cast<SectionType>(typeRaw);
        if (!rangeFits(section.offset, section.size, info.totalFileSize)) {
            return Status::error(StatusCode::CorruptData, "Section range exceeds file size");
        }
    }
    return Status::ok();
}

} // namespace

Result<FileHeaderInfo> inspectCyprismeHeader(ByteSpan bytes) {
    FileHeaderInfo info{};
    DirectoryRange directory{};
    const std::size_t headSize = std::min<std::size_t>(bytes.size(), kCyprismeHeaderSize);
    if (Status st = parseHeader(bytes.first(headSize), bytes.size(), info, directory); !st) {
        return st;
    }
    if (Status st = parseDirectory(bytes.subspan(static_cast<std::size_t>(directory.offset), directory.size), info);
        !st) {
        return st;
    }
    return info;
}

Status detail::readFileRange(std::istream& file, u64 offset, MutableByteSpan out) {
    file.clear();
    if (!file.seekg(static_cast<std::streamoff>(offset), std::ios::beg) ||
        (!out.empty() && !file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size())))) {
        return Status::error(StatusCode::IoError, "Failed to read file");
    }
    return Status::ok();
}

Result<FileHeaderInfo> detail::readFileHead(std::istream& file) {
    file.seekg(0, std::ios::end);
    const auto end = file.tellg();
    if (!file || end < 0) {
        return Result<FileHeaderInfo>::error(StatusCode::IoError, "Failed to query file size");
    }
    const auto fileSize = static_cast<u64>(end);
    std::array<u8, kCyprismeHeaderSize> head{};
    const MutableByteSpan headBytes(head.data(), static_cast<std::size_t>(std::min<u64>(fileSize, head.size())));
    if (Status st = readFileRange(file, 0u, headBytes); !st) {
        return st;
    }
    FileHeaderInfo info{};
    DirectoryRange directory{};
    if (Status st = parseHeader(headBytes, fileSize, info, directory); !st) {
        return st;
    }
    std::vector<u8> directoryBytes(directory.size); // not more than the file has
    if (Status st = readFileRange(file, directory.offset, directoryBytes); !st) {
        return st;
    }
    if (Status st = parseDirectory(directoryBytes, info); !st) {
        return st;
    }
    return info;
}

namespace {

/// Where `readAsset` takes the sections and the pages it reads: a file in memory, or an open one of which
/// only these ranges are read.
class ByteSource {
public:
    explicit ByteSource(ByteSpan bytes) noexcept : bytes_(bytes) {}
    explicit ByteSource(std::istream& file) noexcept : file_(&file) {}

    /// A range that is inside the file. The bytes are valid until the next call.
    [[nodiscard]] Result<ByteSpan> read(u64 offset, u64 size) {
        if (file_ == nullptr) {
            return bytes_.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(size));
        }
        buffer_.resize(static_cast<std::size_t>(size));
        if (Status st = detail::readFileRange(*file_, offset, buffer_); !st) {
            return st;
        }
        return ByteSpan(buffer_);
    }

private:
    ByteSpan bytes_{};
    std::istream* file_ = nullptr;
    std::vector<u8> buffer_;
};

/// Everything of the asset but its content hash, for a header already checked.
[[nodiscard]] Result<CyprismeAsset> readAsset(ByteSource& source, const FileHeaderInfo& hdr,
                                              const ReadOptions& options) {
    CyprismeAsset asset{};
    asset.formatMajor = hdr.formatMajor;
    asset.formatMinor = hdr.formatMinor;
    asset.meshFlags = hdr.meshFlags;
    asset.contentHash64 = hdr.contentHash64;

    for (const auto& s : hdr.sections) {
        asset.hasSkippedSections = asset.hasSkippedSections || !isSectionRead(s.type, options);
    }

    // 1. MeshHeader (required)
    const auto* meshHdrSec = findSection(hdr.sections, SectionType::MeshHeader);
    if (!meshHdrSec) {
        return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Missing MeshHeader section");
    }
    {
        const auto section = source.read(meshHdrSec->offset, meshHdrSec->size);
        if (!section) {
            return section.status();
        }
        detail::ByteReader r(section.value());
        u8 posMode = 0;
        u8 uvFp16 = 1;
        u16 pad = 0;
        u32 submeshCount = 0;
        if (!r.readAabb(asset.localAabb) || !r.readSphere(asset.boundingSphere) ||
            !r.readU8(posMode) || !r.readU8(uvFp16) || !r.readU16(pad) ||
            !r.readVec3(asset.quantization.origin) || !r.readVec3(asset.quantization.scale) ||
            !r.readU32(asset.maxMeshletVertices) || !r.readU32(asset.maxMeshletTriangles) ||
            !r.readU32(asset.maxLodLevel) || !r.readU32(submeshCount)) {
            return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                "Truncated MeshHeader section");
        }
        asset.quantization.positionMode = static_cast<PositionQuantizationMode>(posMode);
        asset.quantization.uvUseFloat16 = uvFp16;
        if (!countFits(r, submeshCount)) {
            return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
        }
        asset.submeshes.resize(submeshCount);
        for (u32 i = 0; i < submeshCount; ++i) {
            u32 sf = 0;
            if (!r.readU32(asset.submeshes[i].materialIndex) ||
                !r.readU32(asset.submeshes[i].firstMeshlet) ||
                !r.readU32(asset.submeshes[i].meshletCount) ||
                !r.readU32(asset.submeshes[i].firstTriangle) ||
                !r.readU32(asset.submeshes[i].triangleCount) || !r.readU32(sf) ||
                !r.readAabb(asset.submeshes[i].localAabb)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated SubmeshRange");
            }
            asset.submeshes[i].surfaceFlags = static_cast<SurfaceFlags>(sf);
        }
    }

    // 2. MaterialsAndSurfaceFlags
    if (const auto* matSec = findSection(hdr.sections, SectionType::MaterialsAndSurfaceFlags)) {
        const auto section = source.read(matSec->offset, matSec->size);
        if (!section) {
            return section.status();
        }
        detail::ByteReader r(section.value());
        u32 matCount = 0;
        if (!r.readU32(matCount)) {
            return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                "Truncated Materials section");
        }
        if (!countFits(r, matCount)) {
            return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
        }
        asset.materials.resize(matCount);
        for (u32 i = 0; i < matCount; ++i) {
            u32 sf = 0;
            if (!r.readString(asset.materials[i].name) || !r.readU32(sf) ||
                !r.readF32(asset.materials[i].alphaCutoff) ||
                !r.readU32(asset.materials[i].userTag)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated MaterialSlot");
            }
            asset.materials[i].flags = static_cast<SurfaceFlags>(sf);
        }
    }

    // 3. StreamingPageTable (always loaded when present so on-demand paging works)
    if (const auto* ptSec = findSection(hdr.sections, SectionType::StreamingPageTable)) {
        const auto section = source.read(ptSec->offset, ptSec->size);
        if (!section) {
            return section.status();
        }
        detail::ByteReader r(section.value());
        u32 pageCount = 0;
        if (!r.readU32(pageCount)) {
            return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                "Truncated StreamingPageTable");
        }
        if (!countFits(r, pageCount)) {
            return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
        }
        const auto* blobSec = findSection(hdr.sections, SectionType::StreamingPagesBlob);
        asset.pageTable.resize(pageCount);
        for (u32 i = 0; i < pageCount; ++i) {
            auto& d = asset.pageTable[i];
            if (!r.readU32(d.pageIndex) || !r.readU32(d.flags) || !r.readU32(d.lodMin) ||
                !r.readU32(d.lodMax) || !r.readU64(d.blobOffset) || !r.readU32(d.compressedSize) ||
                !r.readU32(d.uncompressedSize) || !r.readU32(d.meshletCount) ||
                !r.readU32(d.vertexCount) || !r.readU32(d.meshletVertexRefCount) ||
                !r.readU32(d.meshletTriangleByteCount) || !r.readU64(d.pageHash64)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated StreamingPageDesc");
            }
            // Pages that are not loaded now are allocated and read later from what is said here.
            if (blobSec && !rangeFits(d.blobOffset, d.compressedSize, blobSec->size)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Page blob range out of bounds");
            }
        }
    }

    // 4. DagHierarchy (skipped if loadProxiesOnly)
    if (isSectionRead(SectionType::DagHierarchy, options)) {
        if (const auto* dagSec = findSection(hdr.sections, SectionType::DagHierarchy)) {
            const auto section = source.read(dagSec->offset, dagSec->size);
            if (!section) {
                return section.status();
            }
            detail::ByteReader r(section.value());
            u32 groupCount = 0;
            u32 nodeCount = 0;
            if (!r.readU32(groupCount) || !r.readU32(nodeCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated DagHierarchy header");
            }
            if (!countFits(r, groupCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.dagGroups.resize(groupCount);
            for (u32 i = 0; i < groupCount; ++i) {
                if (!r.readGpuClusterGroup(asset.dagGroups[i])) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated DagClusterGroup");
                }
            }
            if (!countFits(r, nodeCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.dagNodes.resize(nodeCount);
            for (u32 i = 0; i < nodeCount; ++i) {
                if (!r.readGpuDagNode(asset.dagNodes[i])) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated DagNode");
                }
            }
        }
        if (const auto* travSec = findSection(hdr.sections, SectionType::DagTraversal)) {
            const auto traversal = source.read(travSec->offset, travSec->size);
            if (!traversal) {
                return traversal.status();
            }
            const Status st = readDagTraversal(traversal.value(), asset);
            if (!st) {
                return st;
            }
        }
    }

    // 5. StreamingPagesBlob (load all, root only, or none if loadProxiesOnly)
    if (!options.loadProxiesOnly && (options.loadAllPages || options.loadRootPageOnly)) {
        if (const auto* blobSec = findSection(hdr.sections, SectionType::StreamingPagesBlob)) {
            for (const auto& desc : asset.pageTable) {
                if (options.loadRootPageOnly && !desc.isRootPage() && desc.pageIndex != 0u) {
                    continue;
                }
                if (!rangeFits(desc.blobOffset, desc.compressedSize, blobSec->size)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Page blob range out of bounds");
                }
                const auto pageBytes = source.read(blobSec->offset + desc.blobOffset, desc.compressedSize);
                if (!pageBytes) {
                    return pageBytes.status();
                }
                auto pageRes = decodePageBlob(pageBytes.value(), desc, asset.quantization.positionMode,
                                              options.skipShadingAttributes);
                if (!pageRes) {
                    return pageRes.status();
                }
                asset.pages.push_back(pageRes.takeValue());
            }
        }
    }

    // 6. SkeletalData
    if (isSectionRead(SectionType::SkeletalData, options)) {
        if (const auto* skelSec = findSection(hdr.sections, SectionType::SkeletalData)) {
            const auto section = source.read(skelSec->offset, skelSec->size);
            if (!section) {
                return section.status();
            }
            detail::ByteReader r(section.value());
            u32 boneCount = 0;
            u32 infoCount = 0;
            u32 boneListCount = 0;
            if (!r.readU32(boneCount) || !r.readU32(infoCount) || !r.readU32(boneListCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated SkeletalData header");
            }
            if (!countFits(r, boneCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.skeletal.bones.resize(boneCount);
            for (u32 i = 0; i < boneCount; ++i) {
                auto& b = asset.skeletal.bones[i];
                if (!r.readString(b.name) || !r.readI32(b.parentIndex) ||
                    !r.readMat4(b.inverseBindMatrix) || !r.readMat4(b.bindLocalMatrix)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated SkeletonBone");
                }
            }
            if (!countFits(r, infoCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.skeletal.meshletSkinInfos.resize(infoCount);
            for (u32 i = 0; i < infoCount; ++i) {
                auto& si = asset.skeletal.meshletSkinInfos[i];
                if (!r.readU32(si.boneListOffset) || !r.readU32(si.boneCount) ||
                    !r.readU32(si.firstBoneIndex) || !r.readU32(si.lastBoneIndex) ||
                    !r.readFloat4(si.envelopeSphere)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated MeshletSkinInfo");
                }
            }
            if (!countFits(r, boneListCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.skeletal.meshletBoneIndices.resize(boneListCount);
            for (u32 i = 0; i < boneListCount; ++i) {
                if (!r.readU16(asset.skeletal.meshletBoneIndices[i])) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated MeshletBoneIndices");
                }
            }
        }
    }

    // 7. MorphTargets
    if (isSectionRead(SectionType::MorphTargets, options)) {
        if (const auto* morphSec = findSection(hdr.sections, SectionType::MorphTargets)) {
            const auto section = source.read(morphSec->offset, morphSec->size);
            if (!section) {
                return section.status();
            }
            detail::ByteReader r(section.value());
            u32 targetCount = 0;
            if (!r.readU32(targetCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated MorphTargets header");
            }
            if (!countFits(r, targetCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.morphTargets.resize(targetCount);
            for (u32 i = 0; i < targetCount; ++i) {
                auto& mt = asset.morphTargets[i];
                u32 deltaCount = 0;
                if (!r.readString(mt.name) || !r.readF32(mt.defaultWeight) ||
                    !r.readU32(deltaCount)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated MorphTargetData");
                }
                if (!countFits(r, deltaCount)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
                }
                mt.deltas.resize(deltaCount);
                for (u32 d = 0; d < deltaCount; ++d) {
                    if (!r.readU32(mt.deltas[d].vertexIndex) ||
                        !r.readVec3(mt.deltas[d].positionDelta) ||
                        !r.readVec3(mt.deltas[d].normalDelta)) {
                        return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                            "Truncated MorphTargetDelta");
                    }
                }
            }
            if (const auto* rangeSec = findSection(hdr.sections, SectionType::MorphTargetPageRanges)) {
                const auto ranges = source.read(rangeSec->offset, rangeSec->size);
                if (!ranges) {
                    return ranges.status();
                }
                const Status st = readMorphPageRanges(ranges.value(), asset);
                if (!st) {
                    return st;
                }
            }
        }
    }

    // 8. RtMetadata
    if (isSectionRead(SectionType::RtMetadata, options)) {
        if (const auto* rtSec = findSection(hdr.sections, SectionType::RtMetadata)) {
            const auto section = source.read(rtSec->offset, rtSec->size);
            if (!section) {
                return section.status();
            }
            detail::ByteReader r(section.value());
            u32 groupCount = 0;
            if (!r.readU32(asset.rtMetadata.fallbackLodLevel) ||
                !r.readU32(asset.rtMetadata.allowDynamicUpdate) || !r.readU32(groupCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated RtMetadata header");
            }
            if (!countFits(r, groupCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.rtMetadata.clusterGroups.resize(groupCount);
            for (u32 i = 0; i < groupCount; ++i) {
                auto& cg = asset.rtMetadata.clusterGroups[i];
                u32 sf = 0;
                if (!r.readU32(cg.groupIndex) || !r.readU32(cg.firstMeshlet) ||
                    !r.readU32(cg.meshletCount) || !r.readU32(cg.pageIndex) || !r.readU32(sf) ||
                    !r.readAabb(cg.localAabb)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated RtClusterGroupRange");
                }
                cg.surfaceFlags = static_cast<SurfaceFlags>(sf);
            }
        }
    }

    // 9. CollisionProxy
    if (const auto* colSec = findSection(hdr.sections, SectionType::CollisionProxy)) {
        const auto proxy = source.read(colSec->offset, colSec->size);
        if (!proxy) {
            return proxy.status();
        }
        const Status st = readProxyMesh(proxy.value(), asset.collisionProxy);
        if (!st) {
            return st;
        }
    }

    // 10. VisibilityProxy
    if (const auto* visSec = findSection(hdr.sections, SectionType::VisibilityProxy)) {
        const auto proxy = source.read(visSec->offset, visSec->size);
        if (!proxy) {
            return proxy.status();
        }
        const Status st = readProxyMesh(proxy.value(), asset.visibilityProxy);
        if (!st) {
            return st;
        }
    }

    // 11. UserChunks
    if (isSectionRead(SectionType::UserChunks, options)) {
        if (const auto* userSec = findSection(hdr.sections, SectionType::UserChunks)) {
            const auto section = source.read(userSec->offset, userSec->size);
            if (!section) {
                return section.status();
            }
            detail::ByteReader r(section.value());
            u32 chunkCount = 0;
            if (!r.readU32(chunkCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated UserChunks section");
            }
            if (!countFits(r, chunkCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.userChunks.resize(chunkCount);
            for (u32 i = 0; i < chunkCount; ++i) {
                u32 payloadSize = 0;
                ByteSpan payloadSpan;
                if (!r.readU32(asset.userChunks[i].fourCC) || !r.readU32(payloadSize) ||
                    !r.readSpan(payloadSize, payloadSpan)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated UserChunk");
                }
                asset.userChunks[i].payload.assign(payloadSpan.begin(), payloadSpan.end());
            }
        }
    }

    // 12. OpacityMicromaps (optional)
    if (isSectionRead(SectionType::OpacityMicromaps, options)) {
        if (const auto* ommSec = findSection(hdr.sections, SectionType::OpacityMicromaps)) {
            const auto section = source.read(ommSec->offset, ommSec->size);
            if (!section) {
                return section.status();
            }
            detail::ByteReader r(section.value());
            u32 stateMode = 2u;
            u32 entryCount = 0u;
            u32 triIndexCount = 0u;
            u32 submeshCount = 0u;
            u32 arrayByteCount = 0u;
            if (!r.readU32(stateMode) || !r.readU32(entryCount) || !r.readU32(triIndexCount) ||
                !r.readU32(submeshCount) || !r.readU32(arrayByteCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated OpacityMicromaps header");
            }
            asset.ommData.stateMode = stateMode;
            if (!countFits(r, entryCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.ommData.entries.resize(entryCount);
            for (u32 i = 0; i < entryCount; ++i) {
                if (!r.readU32(asset.ommData.entries[i].subdivisionLevel) ||
                    !r.readU32(asset.ommData.entries[i].dataOffset)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated OmmEntryDesc");
                }
            }
            if (!countFits(r, triIndexCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.ommData.triangleOmmIndices.resize(triIndexCount);
            for (u32 i = 0; i < triIndexCount; ++i) {
                if (!r.readI32(asset.ommData.triangleOmmIndices[i])) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated triangleOmmIndices");
                }
            }
            if (!countFits(r, submeshCount)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData, "Count larger than its section");
            }
            asset.ommData.submeshes.resize(submeshCount);
            for (u32 i = 0; i < submeshCount; ++i) {
                if (!r.readU32(asset.ommData.submeshes[i].materialIndex) ||
                    !r.readU32(asset.ommData.submeshes[i].firstTriangle) ||
                    !r.readU32(asset.ommData.submeshes[i].triangleCount)) {
                    return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                        "Truncated OmmSubmeshRange");
                }
            }
            ByteSpan arrSpan;
            if (!r.readSpan(arrayByteCount, arrSpan)) {
                return Result<CyprismeAsset>::error(StatusCode::CorruptData,
                                                    "Truncated OMM micromapArray");
            }
            asset.ommData.micromapArray.assign(arrSpan.begin(), arrSpan.end());
        }
    }

    return asset;
}

} // namespace

Result<CyprismeAsset> readCyprismeFromMemory(ByteSpan bytes, const ReadOptions& options) {
    CYI_SCOPE("Cyprisme.Runtime.ReadMemory");
    const auto headerRes = inspectCyprismeHeader(bytes);
    if (!headerRes) {
        return headerRes.status();
    }
    const auto& hdr = headerRes.value();

    if (options.verifyContentHash) {
        const u64 computedHash = hash64(bytes.subspan(
            kCyprismeHeaderSize, static_cast<std::size_t>(hdr.totalFileSize - kCyprismeHeaderSize)));
        if (computedHash != hdr.contentHash64) {
            return Result<CyprismeAsset>::error(StatusCode::ChecksumMismatch,
                                                "Cyprisme contentHash64 mismatch");
        }
    }
    ByteSource source(bytes);
    return readAsset(source, hdr, options);
}

Result<CyprismeAsset> readCyprismeFromFile(std::string_view filePath, const ReadOptions& options) {
    CYI_SCOPE("Cyprisme.Runtime.ReadFile");
    // Every page: the file is read whole, which its hash needs. Otherwise, only what is asked for: a
    // hash of the whole file would cost the reading that the options avoid, and each page has its own.
    const bool everyPage = options.loadAllPages && !options.loadRootPageOnly && !options.loadProxiesOnly;
    if (everyPage && options.verifyContentHash) {
        auto bytesRes = loadFileBytes(filePath);
        if (!bytesRes) {
            return bytesRes.status();
        }
        return readCyprismeFromMemory(bytesRes.value(), options);
    }
    std::ifstream file(detail::utf8Path(filePath), std::ios::binary); // UTF-8 name: see utf8Path()
    if (!file) {
        return Result<CyprismeAsset>::error(StatusCode::IoError, "Failed to open file");
    }
    const auto head = detail::readFileHead(file);
    if (!head) {
        return head.status();
    }
    ByteSource source(file);
    return readAsset(source, head.value(), options);
}

Result<PageBlobLayout> inspectCyprismePageBlob(ByteSpan compressedPageBytes) {
    ParsedPageBlob parsed{};
    if (Status st = parsePageBlob(compressedPageBytes, parsed); !st) {
        return st;
    }
    return parsed.layout;
}

Status decodeCyprismePageBlobInto(ByteSpan compressedPageBytes, const StreamingPageDesc& desc,
                                  PositionQuantizationMode expectedPosMode,
                                  const PageDecodeTargets& targets) {
    CYI_SCOPE("Cyprisme.Runtime.DecodePageInto");
    ParsedPageBlob parsed{};
    if (Status st = preparePageBlob(compressedPageBytes, desc, expectedPosMode, parsed); !st) {
        return st;
    }
    return decodeParsedPage(parsed, targets);
}

Result<MeshletPageData> decodeCyprismePageBlob(ByteSpan compressedPageBytes,
                                               const StreamingPageDesc& desc,
                                               PositionQuantizationMode expectedPosMode,
                                               bool skipShadingAttributes) {
    CYI_SCOPE("Cyprisme.Runtime.DecodePage");
    return decodePageBlob(compressedPageBytes, desc, expectedPosMode, skipShadingAttributes);
}

Result<MeshletPageData> readCyprismePageFromMemory(ByteSpan fileBytes, const CyprismeAsset& asset,
                                                   u32 pageIndex, bool skipShadingAttributes) {
    CYI_SCOPE("Cyprisme.Runtime.ReadPageMemory");
    auto headerRes = inspectCyprismeHeader(fileBytes);
    if (!headerRes) {
        return headerRes.status();
    }
    const auto* blobSec = findSection(headerRes.value().sections, SectionType::StreamingPagesBlob);
    if (!blobSec) {
        return Result<MeshletPageData>::error(StatusCode::NotFound,
                                              "Missing StreamingPagesBlob section");
    }

    const StreamingPageDesc* desc = asset.findPageDesc(pageIndex);
    if (!desc) {
        return Result<MeshletPageData>::error(StatusCode::NotFound, "Page index not found");
    }
    if (!rangeFits(desc->blobOffset, desc->compressedSize, blobSec->size)) {
        return Result<MeshletPageData>::error(StatusCode::CorruptData,
                                              "Page offset exceeds StreamingPagesBlob");
    }

    const ByteSpan pageSpan = fileBytes.subspan(
        static_cast<std::size_t>(blobSec->offset + desc->blobOffset), desc->compressedSize);
    return decodePageBlob(pageSpan, *desc, asset.quantization.positionMode, skipShadingAttributes);
}

Result<MeshletPageData> readCyprismePageFromFile(std::string_view filePath,
                                                 const CyprismeAsset& asset, u32 pageIndex,
                                                 bool skipShadingAttributes) {
    CYI_SCOPE("Cyprisme.Runtime.ReadPageFile");
    std::ifstream file(detail::utf8Path(filePath), std::ios::binary); // UTF-8 name: see utf8Path()
    if (!file) {
        return Result<MeshletPageData>::error(StatusCode::IoError, "Failed to open file");
    }

    // Only the header and the directory, then the page.
    const auto head = detail::readFileHead(file);
    if (!head) {
        return head.status();
    }
    const auto* blobSec = findSection(head.value().sections, SectionType::StreamingPagesBlob);
    if (!blobSec) {
        return Result<MeshletPageData>::error(StatusCode::NotFound, "Missing StreamingPagesBlob section");
    }
    const StreamingPageDesc* desc = asset.findPageDesc(pageIndex);
    if (!desc) {
        return Result<MeshletPageData>::error(StatusCode::NotFound, "Page index not found");
    }
    if (!rangeFits(desc->blobOffset, desc->compressedSize, blobSec->size)) {
        return Result<MeshletPageData>::error(StatusCode::CorruptData, "Page offset exceeds StreamingPagesBlob");
    }

    std::vector<u8> pageBytes(desc->compressedSize);
    if (Status st = detail::readFileRange(file, blobSec->offset + desc->blobOffset, pageBytes); !st) {
        return st;
    }
    return decodePageBlob(pageBytes, *desc, asset.quantization.positionMode, skipShadingAttributes);
}

} // namespace cyprisme
