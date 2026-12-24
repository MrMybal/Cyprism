#include "detail/Trace.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/cook/ParallelFor.h"
#include "cyprisme/core/Hash.h"
#include "cyprisme/core/Version.h"
#include "cyprisme/runtime/Reader.h"
#include "detail/BinaryCodec.h"
#include "detail/FileWrite.h"
#include "detail/MeshoptApi.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace cyprisme {
namespace {

struct EncodedSection {
    SectionType type;
    u32 flags = 0;
    std::vector<u8> bytes;
    /// Optional scattered payload (streaming page blob): pieces copied straight into the output at
    /// `pieceOffsets` (relative to the section start); gaps are zero padding.
    const std::vector<std::vector<u8>>* pieces = nullptr;
    const std::vector<u64>* pieceOffsets = nullptr;
    u64 piecesSize = 0;

    [[nodiscard]] u64 size() const noexcept {
        return pieces ? piecesSize : static_cast<u64>(bytes.size());
    }
};

struct EncodedPage {
    Status status = Status::ok();
    std::vector<u8> bytes;
    StreamingPageDesc desc{};
};

[[nodiscard]] Result<std::vector<u8>> encodeVertexStream(const void* data, std::size_t count,
                                                         std::size_t stride, int level) {
    if (count == 0) {
        return std::vector<u8>{};
    }
    const std::size_t bound = meshopt_encodeVertexBufferBound(count, stride);
    std::vector<u8> encoded(bound);
    const std::size_t written =
        meshopt_encodeVertexBufferLevel(encoded.data(), encoded.size(), data, count, stride,
                                        std::clamp(level, 0, 3), /*version=*/1);
    if (written == 0) {
        return Result<std::vector<u8>>::error(StatusCode::InternalError,
                                              "meshopt_encodeVertexBufferLevel failed");
    }
    encoded.resize(written);
    return encoded;
}

[[nodiscard]] std::vector<u8> serializeProxyMesh(const ProxyMeshData& proxy) {
    detail::ByteWriter w;
    const u32 vertexCount = static_cast<u32>(proxy.positions.size());
    const u32 indexCount = static_cast<u32>(proxy.indices.size());
    const u32 hasUv0 = (!proxy.uv0.empty() && proxy.uv0.size() == proxy.positions.size()) ? 1u : 0u;
    w.writeU32(vertexCount);
    w.writeU32(indexCount);
    w.writeU32(hasUv0);
    w.writeAabb(proxy.localAabb);
    for (const auto& p : proxy.positions) {
        w.writeVec3(p);
    }
    for (u32 idx : proxy.indices) {
        w.writeU32(idx);
    }
    const u32 triCount = indexCount / 3u;
    for (u32 t = 0; t < triCount; ++t) {
        w.writeU16(t < proxy.triangleMaterialIds.size() ? proxy.triangleMaterialIds[t] : 0u);
    }
    for (u32 t = 0; t < triCount; ++t) {
        const SurfaceFlags sf =
            t < proxy.triangleFlags.size() ? proxy.triangleFlags[t] : SurfaceFlags::DefaultOpaque;
        w.writeU32(static_cast<u32>(sf));
    }
    if (hasUv0 != 0u) {
        for (const auto& uv : proxy.uv0) {
            w.writeVec2(uv);
        }
    }
    return std::move(w.buffer());
}

[[nodiscard]] EncodedPage encodePage(const CyprismeAsset& asset, const MeshletPageData* page,
                                     const WriteOptions& options) {
    // Encode streams
    Result<std::vector<u8>> posEnc = std::vector<u8>{};
    std::size_t rawPosBytes = 0;
    switch (asset.quantization.positionMode) {
    case PositionQuantizationMode::Float32:
        rawPosBytes = page->positionsFloat.size() * sizeof(gpu::GpuPositionFloat4);
        posEnc = encodeVertexStream(page->positionsFloat.data(), page->vertexCount,
                                    sizeof(gpu::GpuPositionFloat4),
                                    options.vertexCompressionLevel);
        break;
    case PositionQuantizationMode::Unorm16:
        rawPosBytes = page->positionsQ16.size() * sizeof(gpu::GpuPositionQuantized);
        posEnc = encodeVertexStream(page->positionsQ16.data(), page->vertexCount,
                                    sizeof(gpu::GpuPositionQuantized),
                                    options.vertexCompressionLevel);
        break;
    case PositionQuantizationMode::Unorm21:
        rawPosBytes = page->positionsQ21.size() * sizeof(gpu::GpuPositionQuantized21);
        posEnc = encodeVertexStream(page->positionsQ21.data(), page->vertexCount,
                                    sizeof(gpu::GpuPositionQuantized21),
                                    options.vertexCompressionLevel);
        break;
    }
    if (!posEnc) {
        EncodedPage failed{};
        failed.status = posEnc.status();
        return failed;
    }

    const bool hasAttr = page->hasAttributes && !page->attributes.empty();
    const bool hasExtra = page->hasExtraAttributes && !page->attributesExtra.empty();
    const bool hasSkin = page->hasSkinning && !page->skinWeights.empty();

    Result<std::vector<u8>> attrEnc = std::vector<u8>{};
    if (hasAttr) {
        attrEnc = encodeVertexStream(page->attributes.data(), page->vertexCount,
                                     sizeof(gpu::GpuVertexAttribQuantized),
                                     options.vertexCompressionLevel);
        if (!attrEnc) {
            EncodedPage failed{};
            failed.status = attrEnc.status();
            return failed;
        }
    }

    Result<std::vector<u8>> extraEnc = std::vector<u8>{};
    if (hasExtra) {
        extraEnc = encodeVertexStream(page->attributesExtra.data(), page->vertexCount,
                                      sizeof(gpu::GpuVertexAttribExtra),
                                      options.vertexCompressionLevel);
        if (!extraEnc) {
            EncodedPage failed{};
            failed.status = extraEnc.status();
            return failed;
        }
    }

    Result<std::vector<u8>> skinEnc = std::vector<u8>{};
    if (hasSkin) {
        skinEnc = encodeVertexStream(page->skinWeights.data(), page->vertexCount,
                                     sizeof(gpu::GpuSkinWeights),
                                     options.vertexCompressionLevel);
        if (!skinEnc) {
            EncodedPage failed{};
            failed.status = skinEnc.status();
            return failed;
        }
    }

    // The bones after the fourth, a stream of its own at the end of the page.
    const bool hasMoreBones = hasSkin && !page->skinWeightsMore.empty();
    Result<std::vector<u8>> moreEnc = std::vector<u8>{};
    if (hasMoreBones) {
        moreEnc = encodeVertexStream(page->skinWeightsMore.data(), page->vertexCount,
                                     sizeof(gpu::GpuSkinWeights),
                                     options.vertexCompressionLevel);
        if (!moreEnc) {
            EncodedPage failed{};
            failed.status = moreEnc.status();
            return failed;
        }
    }

    std::vector<u8> mVertEnc;
    if (!page->meshletVertices.empty()) {
        const std::size_t bound = meshopt_encodeIndexSequenceBound(
            page->meshletVertices.size(), std::max<std::size_t>(page->vertexCount, 1u));
        mVertEnc.resize(bound);
        const std::size_t written = meshopt_encodeIndexSequence(
            mVertEnc.data(), mVertEnc.size(), page->meshletVertices.data(),
            page->meshletVertices.size());
        if (written == 0) {
            EncodedPage failed{};
            failed.status =
                Status::error(StatusCode::InternalError, "meshopt_encodeIndexSequence failed");
            return failed;
        }
        mVertEnc.resize(written);
    }

    detail::ByteWriter pw;
    pw.reserve(64u + page->meshlets.size() * sizeof(gpu::GpuMeshlet) + posEnc.value().size() +
               attrEnc.value().size() + extraEnc.value().size() + skinEnc.value().size() +
               mVertEnc.size() + page->meshletTriangles.size());
    pw.writeU32(page->pageIndex);
    pw.writeU32(page->flags);
    pw.writeU32(page->lodMin);
    pw.writeU32(page->lodMax);
    pw.writeU32(page->vertexCount);
    pw.writeU32(static_cast<u32>(page->meshlets.size()));
    pw.writeU32(static_cast<u32>(page->meshletVertices.size()));
    pw.writeU32(static_cast<u32>(page->meshletTriangles.size()));
    const u8 streamMask = static_cast<u8>((hasAttr ? 1u : 0u) | (hasExtra ? 2u : 0u) |
                                          (hasSkin ? 4u : 0u) | (hasMoreBones ? 8u : 0u));
    pw.writeU8(streamMask);
    pw.writeU8(static_cast<u8>(asset.quantization.positionMode));
    pw.writeU16(0u);
    pw.writeU32(static_cast<u32>(posEnc.value().size()));
    pw.writeU32(static_cast<u32>(attrEnc.value().size()));
    pw.writeU32(static_cast<u32>(extraEnc.value().size()));
    pw.writeU32(static_cast<u32>(skinEnc.value().size()));
    pw.writeU32(static_cast<u32>(mVertEnc.size()));
    pw.writeU32(static_cast<u32>(page->meshletTriangles.size()));

    for (const auto& m : page->meshlets) {
        pw.writeGpuMeshlet(m);
    }
    pw.writeBytes(posEnc.value().data(), posEnc.value().size());
    pw.writeBytes(attrEnc.value().data(), attrEnc.value().size());
    pw.writeBytes(extraEnc.value().data(), extraEnc.value().size());
    pw.writeBytes(skinEnc.value().data(), skinEnc.value().size());
    pw.writeBytes(mVertEnc.data(), mVertEnc.size());
    pw.writeBytes(page->meshletTriangles.data(), page->meshletTriangles.size());
    if (hasMoreBones) {
        pw.writeU32(static_cast<u32>(moreEnc.value().size()));
        pw.writeBytes(moreEnc.value().data(), moreEnc.value().size());
    }

    const u64 pageHash = hash64(pw.buffer());
    const std::size_t uncompressedSize =
        page->meshlets.size() * sizeof(gpu::GpuMeshlet) + rawPosBytes +
        (hasAttr ? page->attributes.size() * sizeof(gpu::GpuVertexAttribQuantized) : 0u) +
        (hasExtra ? page->attributesExtra.size() * sizeof(gpu::GpuVertexAttribExtra) : 0u) +
        (hasSkin ? page->skinWeights.size() * sizeof(gpu::GpuSkinWeights) : 0u) +
        (hasMoreBones ? page->skinWeightsMore.size() * sizeof(gpu::GpuSkinWeights) : 0u) +
        page->meshletVertices.size() * sizeof(u32) + page->meshletTriangles.size();

    StreamingPageDesc desc{};
    desc.pageIndex = page->pageIndex;
    desc.flags = page->flags;
    desc.lodMin = page->lodMin;
    desc.lodMax = page->lodMax;
    desc.blobOffset = 0u; // assigned once all page sizes are known
    desc.compressedSize = static_cast<u32>(pw.size());
    desc.uncompressedSize = static_cast<u32>(uncompressedSize);
    desc.meshletCount = static_cast<u32>(page->meshlets.size());
    desc.vertexCount = page->vertexCount;
    desc.meshletVertexRefCount = static_cast<u32>(page->meshletVertices.size());
    desc.meshletTriangleByteCount = static_cast<u32>(page->meshletTriangles.size());
    desc.pageHash64 = pageHash;
    EncodedPage out{};
    out.desc = desc;
    out.bytes = std::move(pw.buffer());
    return out;
}

/// The page table is made again from the pages, and the sections from what the asset holds: an asset read
/// in part would lose the rest of its file.
[[nodiscard]] Status checkIsWhole(const CyprismeAsset& asset) {
    if (asset.hasSkippedSections) {
        return Status::error(StatusCode::InvalidArgument,
                             "The asset was read without some sections of its file (ReadOptions): writing it would "
                             "lose them. Read it whole, or clear hasSkippedSections to drop them");
    }
    std::vector<const MeshletPageData*> resident;
    buildResidentPageLookup(asset, resident);
    const auto isMissing = [&](const StreamingPageDesc& desc) {
        return (desc.pageIndex < resident.size() ? resident[desc.pageIndex]
                                                 : asset.findResidentPage(desc.pageIndex)) == nullptr;
    };
    if (std::any_of(asset.pageTable.begin(), asset.pageTable.end(), isMissing)) {
        return Status::error(StatusCode::InvalidArgument,
                             "Some pages of the asset are not loaded: writing it would lose them. Load every page, "
                             "or clear pageTable to drop them");
    }
    if (std::any_of(asset.pages.begin(), asset.pages.end(),
                    [](const MeshletPageData& page) { return page.skippedAttributes; })) {
        return Status::error(StatusCode::InvalidArgument,
                             "Some pages were read without their shading attributes: writing the asset would lose them");
    }
    return Status::ok();
}

} // namespace

Result<std::vector<u8>> writeCyprismeToMemory(const CyprismeAsset& asset,
                                              const WriteOptions& options) {
    CYI_SCOPE("Cyprisme.Cook.WriteMemory");
    if (Status st = checkIsWhole(asset); !st) {
        return st;
    }
    std::vector<EncodedSection> sections;
    std::vector<EncodedPage> encodedPages;
    std::vector<std::vector<u8>> blobPieces;
    std::vector<u64> blobOffsets;

    // 1. MeshHeader
    {
        detail::ByteWriter w;
        w.writeAabb(asset.localAabb);
        w.writeSphere(asset.boundingSphere);
        w.writeU8(static_cast<u8>(asset.quantization.positionMode));
        w.writeU8(asset.quantization.uvUseFloat16);
        w.writeU16(0u);
        w.writeVec3(asset.quantization.origin);
        w.writeVec3(asset.quantization.scale);
        w.writeU32(asset.maxMeshletVertices);
        w.writeU32(asset.maxMeshletTriangles);
        w.writeU32(asset.maxLodLevel);
        w.writeU32(static_cast<u32>(asset.submeshes.size()));
        for (const auto& sm : asset.submeshes) {
            w.writeU32(sm.materialIndex);
            w.writeU32(sm.firstMeshlet);
            w.writeU32(sm.meshletCount);
            w.writeU32(sm.firstTriangle);
            w.writeU32(sm.triangleCount);
            w.writeU32(static_cast<u32>(sm.surfaceFlags));
            w.writeAabb(sm.localAabb);
        }
        sections.push_back({SectionType::MeshHeader, 0u, std::move(w.buffer())});
    }

    // 2. MaterialsAndSurfaceFlags
    {
        detail::ByteWriter w;
        w.writeU32(static_cast<u32>(asset.materials.size()));
        for (const auto& mat : asset.materials) {
            w.writeString(mat.name);
            w.writeU32(static_cast<u32>(mat.flags));
            w.writeF32(mat.alphaCutoff);
            w.writeU32(mat.userTag);
        }
        sections.push_back({SectionType::MaterialsAndSurfaceFlags, 0u, std::move(w.buffer())});
    }

    // 3. DagHierarchy
    if (!asset.dagGroups.empty() || !asset.dagNodes.empty()) {
        detail::ByteWriter w;
        w.reserve(8u + (asset.dagGroups.size() + asset.dagNodes.size()) * 64u);
        w.writeU32(static_cast<u32>(asset.dagGroups.size()));
        w.writeU32(static_cast<u32>(asset.dagNodes.size()));
        for (const auto& g : asset.dagGroups) {
            w.writeGpuClusterGroup(g);
        }
        for (const auto& n : asset.dagNodes) {
            w.writeGpuDagNode(n);
        }
        sections.push_back({SectionType::DagHierarchy, 0u, std::move(w.buffer())});
    }

    // 3b. DagTraversal (optional)
    if (!asset.dagTraversal.empty()) {
        const auto& t = asset.dagTraversal;
        detail::ByteWriter w;
        w.reserve(12u + t.nodeCreatedByGroup.size() * 4u + t.groupCullSpheres.size() * 16u);
        w.writeU32(static_cast<u32>(t.nodeCreatedByGroup.size()));
        w.writeU32(static_cast<u32>(t.groupCullSpheres.size()));
        w.writeU32(t.rootNodeStart);
        for (u32 g : t.nodeCreatedByGroup) {
            w.writeU32(g);
        }
        for (const auto& s : t.groupCullSpheres) {
            w.writeSphere(s);
        }
        sections.push_back({SectionType::DagTraversal, 0u, std::move(w.buffer())});
    }

    // 4 & 5. StreamingPagesBlob + StreamingPageTable (sorted deterministically by pageIndex)
    if (!asset.pages.empty()) {
        std::vector<const MeshletPageData*> sortedPages;
        sortedPages.reserve(asset.pages.size());
        for (const auto& p : asset.pages) {
            sortedPages.push_back(&p);
        }
        std::stable_sort(sortedPages.begin(), sortedPages.end(),
                         [](const MeshletPageData* a, const MeshletPageData* b) {
                             return a->pageIndex < b->pageIndex;
                         });

        // Pages are encoded independently (in parallel), then laid out with a serial prefix sum
        // so the blob is identical for any thread count.
        encodedPages.resize(sortedPages.size());
        const cookdetail::JobsScope cookPool(options.jobs, options.workerThreadCount);
        cookdetail::parallelFor(cookPool.jobs(), sortedPages.size(), cookPool.workers(),
                                [&](std::size_t i, u32) {
                                    encodedPages[i] = encodePage(asset, sortedPages[i], options);
                                },
                                /*minItemsPerWorker=*/4u);

        std::vector<StreamingPageDesc> pageDescs;
        pageDescs.reserve(encodedPages.size());
        blobPieces.reserve(encodedPages.size());
        blobOffsets.reserve(encodedPages.size());
        u64 blobCursor = 0;
        for (auto& ep : encodedPages) {
            if (!ep.status) {
                return ep.status;
            }
            blobCursor = alignUp(static_cast<std::size_t>(blobCursor), 16u);
            ep.desc.blobOffset = blobCursor;
            blobOffsets.push_back(blobCursor);
            blobCursor += static_cast<u64>(ep.bytes.size());
            pageDescs.push_back(ep.desc);
            blobPieces.push_back(std::move(ep.bytes));
        }
        encodedPages.clear();


        detail::ByteWriter ptWriter;
        ptWriter.writeU32(static_cast<u32>(pageDescs.size()));
        for (const auto& d : pageDescs) {
            ptWriter.writeU32(d.pageIndex);
            ptWriter.writeU32(d.flags);
            ptWriter.writeU32(d.lodMin);
            ptWriter.writeU32(d.lodMax);
            ptWriter.writeU64(d.blobOffset);
            ptWriter.writeU32(d.compressedSize);
            ptWriter.writeU32(d.uncompressedSize);
            ptWriter.writeU32(d.meshletCount);
            ptWriter.writeU32(d.vertexCount);
            ptWriter.writeU32(d.meshletVertexRefCount);
            ptWriter.writeU32(d.meshletTriangleByteCount);
            ptWriter.writeU64(d.pageHash64);
        }

        sections.push_back({SectionType::StreamingPageTable, 0u, std::move(ptWriter.buffer())});
        EncodedSection blob{SectionType::StreamingPagesBlob, 0u, {}};
        blob.pieces = &blobPieces;
        blob.pieceOffsets = &blobOffsets;
        blob.piecesSize = blobCursor;
        sections.push_back(std::move(blob));
    }

    // 6. SkeletalData
    if (!asset.skeletal.bones.empty() || !asset.skeletal.meshletSkinInfos.empty()) {
        detail::ByteWriter w;
        w.writeU32(static_cast<u32>(asset.skeletal.bones.size()));
        w.writeU32(static_cast<u32>(asset.skeletal.meshletSkinInfos.size()));
        w.writeU32(static_cast<u32>(asset.skeletal.meshletBoneIndices.size()));
        for (const auto& b : asset.skeletal.bones) {
            w.writeString(b.name);
            w.writeI32(b.parentIndex);
            w.writeMat4(b.inverseBindMatrix);
            w.writeMat4(b.bindLocalMatrix);
        }
        for (const auto& si : asset.skeletal.meshletSkinInfos) {
            w.writeU32(si.boneListOffset);
            w.writeU32(si.boneCount);
            w.writeU32(si.firstBoneIndex);
            w.writeU32(si.lastBoneIndex);
            w.writeFloat4(si.envelopeSphere);
        }
        for (u16 bi : asset.skeletal.meshletBoneIndices) {
            w.writeU16(bi);
        }
        sections.push_back({SectionType::SkeletalData, 0u, std::move(w.buffer())});
    }

    // 7. MorphTargets
    if (!asset.morphTargets.empty()) {
        detail::ByteWriter w;
        w.writeU32(static_cast<u32>(asset.morphTargets.size()));
        for (const auto& mt : asset.morphTargets) {
            w.writeString(mt.name);
            w.writeF32(mt.defaultWeight);
            w.writeU32(static_cast<u32>(mt.deltas.size()));
            for (const auto& d : mt.deltas) {
                w.writeU32(d.vertexIndex);
                w.writeVec3(d.positionDelta);
                w.writeVec3(d.normalDelta);
            }
        }
        sections.push_back({SectionType::MorphTargets, 0u, std::move(w.buffer())});

        // 7b. Per-page delta ranges (optional; deltas are then page-local)
        bool anyRanges = false;
        for (const auto& mt : asset.morphTargets) {
            anyRanges = anyRanges || !mt.pageDeltaOffsets.empty();
        }
        if (anyRanges) {
            detail::ByteWriter rw;
            rw.writeU32(static_cast<u32>(asset.morphTargets.size()));
            for (const auto& mt : asset.morphTargets) {
                rw.writeU32(static_cast<u32>(mt.pageDeltaOffsets.size()));
                for (u32 o : mt.pageDeltaOffsets) {
                    rw.writeU32(o);
                }
            }
            sections.push_back({SectionType::MorphTargetPageRanges, 0u, std::move(rw.buffer())});
        }
    }

    // 8. RtMetadata
    if (!asset.rtMetadata.clusterGroups.empty() || asset.rtMetadata.allowDynamicUpdate != 0u) {
        detail::ByteWriter w;
        w.writeU32(asset.rtMetadata.fallbackLodLevel);
        w.writeU32(asset.rtMetadata.allowDynamicUpdate);
        w.writeU32(static_cast<u32>(asset.rtMetadata.clusterGroups.size()));
        for (const auto& cg : asset.rtMetadata.clusterGroups) {
            w.writeU32(cg.groupIndex);
            w.writeU32(cg.firstMeshlet);
            w.writeU32(cg.meshletCount);
            w.writeU32(cg.pageIndex);
            w.writeU32(static_cast<u32>(cg.surfaceFlags));
            w.writeAabb(cg.localAabb);
        }
        sections.push_back({SectionType::RtMetadata, 0u, std::move(w.buffer())});
    }

    // 9. CollisionProxy
    if (!asset.collisionProxy.empty()) {
        sections.push_back(
            {SectionType::CollisionProxy, 0u, serializeProxyMesh(asset.collisionProxy)});
    }

    // 10. VisibilityProxy
    if (!asset.visibilityProxy.empty()) {
        sections.push_back(
            {SectionType::VisibilityProxy, 0u, serializeProxyMesh(asset.visibilityProxy)});
    }

    // 11. UserChunks
    if (!asset.userChunks.empty()) {
        detail::ByteWriter w;
        w.writeU32(static_cast<u32>(asset.userChunks.size()));
        for (const auto& uc : asset.userChunks) {
            w.writeU32(uc.fourCC);
            w.writeU32(static_cast<u32>(uc.payload.size()));
            w.writeBytes(uc.payload.data(), uc.payload.size());
        }
        sections.push_back({SectionType::UserChunks, 0u, std::move(w.buffer())});
    }

    // 12. OpacityMicromaps (optional)
    if (!asset.ommData.empty()) {
        detail::ByteWriter w;
        w.writeU32(asset.ommData.stateMode);
        w.writeU32(static_cast<u32>(asset.ommData.entries.size()));
        w.writeU32(static_cast<u32>(asset.ommData.triangleOmmIndices.size()));
        w.writeU32(static_cast<u32>(asset.ommData.submeshes.size()));
        w.writeU32(static_cast<u32>(asset.ommData.micromapArray.size()));
        for (const auto& e : asset.ommData.entries) {
            w.writeU32(e.subdivisionLevel);
            w.writeU32(e.dataOffset);
        }
        for (i32 idx : asset.ommData.triangleOmmIndices) {
            w.writeI32(idx);
        }
        for (const auto& sm : asset.ommData.submeshes) {
            w.writeU32(sm.materialIndex);
            w.writeU32(sm.firstTriangle);
            w.writeU32(sm.triangleCount);
        }
        w.writeBytes(asset.ommData.micromapArray.data(), asset.ommData.micromapArray.size());
        sections.push_back({SectionType::OpacityMicromaps, 0u, std::move(w.buffer())});
    }

    // Deterministic section order by enum value
    std::stable_sort(sections.begin(), sections.end(),
                     [](const EncodedSection& a, const EncodedSection& b) {
                         return static_cast<u32>(a.type) < static_cast<u32>(b.type);
                     });

    const u32 sectionCount = static_cast<u32>(sections.size());
    const u32 dirOffset = kCyprismeHeaderSize;
    const u64 dirSize = static_cast<u64>(sectionCount) * 24ull;

    // Compute aligned section offsets
    std::vector<SectionDirectoryEntry> directory(sectionCount);
    u64 cursor = alignUp(static_cast<std::size_t>(dirOffset + dirSize), 16u);
    for (u32 i = 0; i < sectionCount; ++i) {
        cursor = alignUp(static_cast<std::size_t>(cursor), 16u);
        directory[i].type = sections[i].type;
        directory[i].flags = sections[i].flags;
        directory[i].offset = cursor;
        directory[i].size = sections[i].size();
        cursor += directory[i].size;
    }
    const u64 totalFileSize = alignUp(static_cast<std::size_t>(cursor), 16u);

    // Assemble payload after 64-byte header first to compute deterministic contentHash64
    detail::ByteWriter out;
    out.reserve(static_cast<std::size_t>(totalFileSize));
    // Placeholder 64-byte header
    out.buffer().resize(kCyprismeHeaderSize, 0u);

    // Directory
    for (const auto& entry : directory) {
        out.writeU32(static_cast<u32>(entry.type));
        out.writeU32(entry.flags);
        out.writeU64(entry.offset);
        out.writeU64(entry.size);
    }

    // Section payloads
    for (u32 i = 0; i < sectionCount; ++i) {
        out.padTo(16);
        const EncodedSection& sec = sections[i];
        if (sec.pieces != nullptr) {
            auto& buf = out.buffer();
            const std::size_t base = buf.size();
            buf.resize(base + static_cast<std::size_t>(sec.piecesSize), 0u);
            for (std::size_t p = 0; p < sec.pieces->size(); ++p) {
                const auto& piece = (*sec.pieces)[p];
                if (!piece.empty()) {
                    std::memcpy(buf.data() + base + (*sec.pieceOffsets)[p], piece.data(),
                                piece.size());
                }
            }
        } else {
            out.writeBytes(sec.bytes.data(), sec.bytes.size());
        }
    }
    out.padTo(16);

    const u64 contentHash = hash64(
        ByteSpan(out.buffer().data() + kCyprismeHeaderSize, out.size() - kCyprismeHeaderSize));

    // Write final 64-byte header
    detail::ByteWriter hdr;
    hdr.writeBytes(kCyprismeMagic, sizeof(kCyprismeMagic));
    hdr.writeU16(CYPRISME_FORMAT_VERSION_MAJOR);
    hdr.writeU16(CYPRISME_FORMAT_VERSION_MINOR);
    hdr.writeU32(static_cast<u32>(asset.meshFlags));
    hdr.writeU64(contentHash);
    hdr.writeU32(sectionCount);
    hdr.writeU32(dirOffset);
    hdr.writeU64(static_cast<u64>(out.size()));
    hdr.padTo(kCyprismeHeaderSize);

    std::memcpy(out.buffer().data(), hdr.buffer().data(), kCyprismeHeaderSize);
    return std::move(out.buffer());
}

Status writeCyprismeToFile(const CyprismeAsset& asset, std::string_view filePath,
                           const WriteOptions& options) {
    CYI_SCOPE("Cyprisme.Cook.WriteFile");
    auto memRes = writeCyprismeToMemory(asset, options);
    if (!memRes) {
        return memRes.status();
    }
    return detail::replaceFile(filePath, memRes.value());
}

} // namespace cyprisme
